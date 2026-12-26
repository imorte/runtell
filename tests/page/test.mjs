// Opens pages in a browser and uses them like a person does: clicks, search, zoom, keyboard.
// A page must not report an error, load anything, or run what is in the names of a record.
//
// usage: node test.mjs <runtell> <browser> <tests/unit> <directory for files>
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const [runtell, browser, records, directory] = process.argv.slice(2);
const profile = path.join(directory, 'profile');
let failures = 0, child, socket;

function check(ok, what) {
    if (ok) return;
    console.error('failed: ' + what);
    failures++;
}

const sleep = ms => new Promise(done => setTimeout(done, ms));

/* ---- The browser ---- */

async function start() {
    const { PATH, SystemRoot } = process.env;
    child = spawn(browser, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + profile,
        '--no-first-run', '--no-sandbox', '--disable-extensions', '--disable-background-networking', '--disable-sync',
        '--disable-component-update', '--use-mock-keychain', '--password-store=basic', 'about:blank'],
        { stdio: 'ignore', env: { PATH, SystemRoot, HOME: profile, TMPDIR: profile } });
    const file = path.join(profile, 'DevToolsActivePort');
    for (let i = 0; i < 200 && !(fs.existsSync(file) && fs.readFileSync(file, 'utf8').includes('\n')); i++) await sleep(100);
    const port = fs.readFileSync(file, 'utf8').split('\n')[0];
    const pages = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
    socket = new WebSocket(pages.find(p => p.type === 'page').webSocketDebuggerUrl);
    await new Promise((done, failed) => { socket.onopen = done; socket.onerror = failed; });
    socket.onmessage = receive;
    for (const domain of ['Runtime', 'Log', 'Page', 'Network']) await call(domain + '.enable');
    /* Otherwise everything moves while we aim at it. */
    await call('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
    await call('Emulation.setDeviceMetricsOverride', { width: 1300, height: 900, deviceScaleFactor: 1, mobile: false });
}

let last = 0;
const waiting = new Map();

function call(method, params = {}) {
    return new Promise(done => {
        waiting.set(++last, done);
        socket.send(JSON.stringify({ id: last, method, params }));
    });
}

function receive(message) {
    const { id, method, params, result, error } = JSON.parse(message.data);
    if (id) {
        if (error) check(false, JSON.stringify(error));
        waiting.get(id)(result || {});
    } else if (method === 'Runtime.exceptionThrown') {
        check(false, 'exception: ' + (params.exceptionDetails.exception?.description || params.exceptionDetails.text));
    } else if (method === 'Log.entryAdded' && params.entry.level === 'error') {
        check(false, 'error: ' + params.entry.text);
    } else if (method === 'Network.requestWillBeSent' && !params.request.url.startsWith('file:')) {
        check(false, 'loads ' + params.request.url);
    }
}

async function read(expression) {
    const { result, exceptionDetails } = await call('Runtime.evaluate', { expression, returnByValue: true });
    if (exceptionDetails) check(false, `${expression}: ${exceptionDetails.exception?.description}`);
    return result?.value;
}

const count = selector => read(`document.querySelectorAll(${JSON.stringify(selector)}).length`);
const text = selector => read(`document.querySelector(${JSON.stringify(selector)})?.textContent ?? ''`);

async function point(selector, part = 0.5) {
    const at = await read(`(() => {
        const e = document.querySelector(${JSON.stringify(selector)});
        if (!e) return null;
        e.scrollIntoView({ block: 'center', behavior: 'instant' });
        const b = e.getBoundingClientRect();
        return [b.left + b.width * ${part}, b.top + b.height / 2];
    })()`);
    check(at, 'there is no ' + selector);
    return at || [0, 0];
}

const mouse = (type, [x, y], button) => call('Input.dispatchMouseEvent', { type, x, y, button, clickCount: button ? 1 : 0 });

async function click(selector) {
    const at = await point(selector);
    await mouse('mouseMoved', at);
    await mouse('mousePressed', at, 'left');
    await mouse('mouseReleased', at, 'left');
    await sleep(50);
}

async function press(key, code) {
    const typed = key === 'Enter' ? '\r' : key.length === 1 ? key : undefined;
    await call('Input.dispatchKeyEvent', { type: 'keyDown', key, text: typed, windowsVirtualKeyCode: code });
    await call('Input.dispatchKeyEvent', { type: 'keyUp', key, windowsVirtualKeyCode: code });
    await sleep(50);
}

/* ---- The pages ---- */

async function open(...args) {
    const page = path.join(directory, args[0] + '-' + path.basename(args.at(-1), '.rec') + '.html');
    try {
        execFileSync(runtell, [...args, '--html', page], { stdio: 'pipe' });
    } catch (e) {
        check(args[0] === 'diff' && e.status === 1, `${args.join(' ')}: ${e.stderr}`);
    }
    await call('Page.navigate', { url: pathToFileURL(page).href });
    for (let i = 0; i < 100 && !(await count('.row')); i++) await sleep(50);
}

const record = name => path.join(records, name + '.rec');

/* Opens the program in this row, or closes it. */
const choose = program => click(`.row[data-program="${program}"] .title`);
const isOpen = program => count(`.more-of[data-details="${program}"]`);

/* The text of each part of some elements. */
const cells = selector => read(`[...document.querySelectorAll(${JSON.stringify(selector)})].map(r => [...r.children].map(c => c.textContent))`);
/* The events of a program: when in each run, what, and the results. */
const steps = async program => (await cells(`.more-of[data-details="${program}"] .step:not(.heads)`)).map(s => s.slice(1).join(' | '));
/* The rows of the table of differences. */
const listed = async () => (await cells('.list tbody tr')).map(r => r.join(' | '));

/*
 * What is drawn in the timeline: [program, run, from, to, thick] with times in ms for each part of
 * a bar, and [program, run, when, numbers] for each mark.
 */
const bars = end => read(`[...document.querySelectorAll('.row')].flatMap(row => {
    const width = row.querySelector('.time').getBoundingClientRect().width, time = x => x / width * ${end};
    return [...row.querySelectorAll('.bar')].flatMap(bar => [...bar.getAttribute('d').matchAll(/M(\\S+) \\S+h(\\S+)v(\\S+)h/g)].map(([, x, w, h]) =>
        [+row.dataset.program, bar.classList.contains('b') ? 'b' : 'a', time(+x), time(+x + +w), +h > 5 ? 'thick' : 'thin']));
})`);
const marks = end => read(`[...document.querySelectorAll('.row')].flatMap(row => {
    const plot = row.querySelector('.time').getBoundingClientRect();
    return [...row.querySelectorAll('.mark')].map(mark => {
        const b = mark.getBoundingClientRect(), side = b.top + b.height / 2 > row.getBoundingClientRect().top + 18 ? 'b' : 'a';
        return [+row.dataset.program, side, ((b.left + b.right) / 2 - plot.left) / plot.width * ${end}, mark.dataset.numbers];
    });
})`);

function same(got, wanted, within, what) {
    const near = got && got.length === wanted.length &&
        got.every((g, i) => g.every((x, k) => typeof x === 'number' ? Math.abs(x - wanted[i][k]) <= within : x === wanted[i][k]));
    check(near, `${what}: ${JSON.stringify(got)}, not ${JSON.stringify(wanted)}`);
}

const headline = () => text('.verdict');
const ticks = () => read(`[...document.querySelectorAll('.tick')].map(t => t.textContent).join(' ')`);

async function testComparison() {
    await open('diff', record('diff/settings.a'), record('diff/settings.b'));
    check(await headline() === 'node app.js: exit 1 in settings.b, exit 0 in settings.a', 'the failure comes first: ' + await headline());
    check((await text('.result')).includes('First difference: .env not found in settings.b, 0.7 ms before exit'), 'and what was different before it: ' + await text('.result'));
    const rows = await listed();
    check(rows.length === 8 && (await text('.found h2')).includes('8'), 'all differences are in a table: ' + rows);
    check(rows[0] === '1 | Config | ./.env | read | not found | node app.js | 0.7 ms', 'the first one: ' + rows[0]);
    check(rows[2] === '3 |  | ./config.json content differs | 2.1 kB | 2.4 kB | node app.js | 0.5 ms', 'other contents: ' + rows[2]);
    check(rows[7] === ' | Process | node app.js | exit 0 | exit 1 |  | ', 'and the end: ' + rows[7]);
    check(await isOpen(0) === 1, 'the program that failed is open');
    await click('.list .go:nth-child(7)');
    check((await text('.stepper')).includes('7 / 8'), 'a difference can be chosen: ' + await text('.stepper'));
    check(await count('.step.chosen') === 1, 'and is marked at its program');
    check(await read('location.hash') === '#7', 'and has an address');
    await press('n', 78);
    check((await text('.stepper')).includes('8 / 8') && (await text('.step.chosen')).includes('exit'), 'n goes on to the end');
    await press('p', 80);
    check((await text('.stepper')).includes('7 / 8'), 'p goes back');
    await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 1, y: 1 });
    await mouse('mouseMoved', await point('.mark'));
    check((await text('.tip')).includes('.env') && !(await read('document.querySelector(".tip").hidden')), 'a mark says what it is');
    await press('Escape', 27);
    check(await count('.more-of') === 0, 'Escape closes the program');
    await open('diff', record('diff/shells.a'), record('diff/shells.b'));
    await click('.row .fold');
    check(await count('.row') === 1, 'a program can be folded');
    await click('.list .go');
    check(await count('.row') === 4 && await isOpen(3) === 1, 'and a difference below it unfolds it');

    await open('diff', record('diff/same.a'), record('diff/same.b'));
    check(await headline() === 'No differences', 'the same twice is no difference');
    check(await count('.mark') === 0 && await count('.list') === 0, 'and has no marks');
    check(await count('.bar') > 0 && await count('.bar:not(.calm)') === 0, 'and nothing stands out');

    await open('diff', record('diff/many.a'), record('diff/many.b'));
    const total = +(await text('.stepper')).match(/\d+(?=\D*$)/)[0];
    check(total > 10 && await count('.list .go') === 10, 'a long table is cut');
    await click('.found .wide');
    check(await count('.list .go') === total, 'and all of it can be shown');
    check(await read(`document.activeElement.matches('.found .wide')`), 'and the focus stays');

    const read_ = (proc, t, result, name) => ({ type: 'file', proc, t, op: 'read', result, path: '$PROJECT/' + name });
    const two = events => [start_(1, 0, 0, 'top'), start_(2, 2000, 1, 'last'), ...events,
        { type: 'exit', proc: 2, t: 4000, code: 0 }, { type: 'exit', proc: 1, t: 5000, code: 0 }].sort((a, b) => a.t - b.t);
    /* The first program was too early in both runs. */
    const late = result => two([read_(1, 1000, 'missing', 'x.json'), read_(2, 3000, result, 'x.json')]);
    const other = hash => [...two([read_(1, 1000, 'ok', 'y.json'), read_(2, 3000, 'ok', 'y.json')]),
        { type: 'content', path: '$PROJECT/y.json', size: 10, hash: hash.repeat(16) }];
    await open('diff', write('found', ['top'], late('ok'), 0), write('lost', ['top'], late('missing'), 0));
    check((await listed()).join() === '1 | File | ./x.json | read | not found | last', 'the best counts: ' + await listed());
    check(await count('[data-program="0"] .mark') === 0 && await count('[data-program="1"] .mark') === 2, 'who saw the same has no mark');
    await open('diff', write('one', ['top'], other('1'), 0), write('other', ['top'], other('2'), 0));
    check((await listed()).join().includes('y.json content differs') && await count('.mark') === 4, 'everybody has read the other contents: ' + await listed());
}

/* What the page says when something failed: only the order of things, and only what is known. */
async function testAnswers() {
    const answers = [
        [['diff', 'diff/shells'], 'node child.js: exit 7 in shells.b, exit 0 in shells.a', 'No other differences'],
        [['diff', 'diff/systems'], 'python3 x.py: exit 1 in systems.b, exit 0 in systems.a', 'First difference: config.json content differs (node app.js), 0.2 ms before exit'],
        [['diff', 'diff/libraries'], 'app: SIGSEGV in libraries.b, exit 0 in libraries.a', 'libssl: /usr/lib/libssl.so.1.1 in libraries.a, /usr/lib/libssl.so.3 in libraries.b, 0.8 ms'],
        [['diff', 'diff/programs'], 'retry cc: SIGKILL in programs.b, not run in programs.a', 'No earlier difference in this process'],
        [['diff', 'diff/many'], '', 'many.b took 3.0 ms longer than many.a'],
        [['show', 'summary/asked'], 'node main.js: exit 1', 'Last unsuccessful call: lib/module.node not found, 4.0 ms before exit'],
        [['show', 'summary/calm'], '', 'Self time: node /opt/npm run version 7.0 ms (70%), date 2.0 ms (20%)'],
    ];
    for (const [[command, name], title, more] of answers) {
        await open(command, ...(command === 'diff' ? [record(name + '.a'), record(name + '.b')] : [record(name)]));
        check(await headline() === title, `${name}: ${await headline()}`);
        check((await text('.result')).includes(more), `${name}: ${await text('.result')}`);
    }
    await open('diff', record('diff/systems.a'), record('diff/systems.b'));
    check((await text('.remarks')).includes('Different systems') && (await text('.remarks')).includes('3 tool files, 2 variables'), 'what is not compared: ' + await text('.remarks'));
    await open('diff', record('diff/old.a'), record('diff/old.b'));
    check((await text('.remarks')).includes('File contents are not compared') && (await text('.remarks')).includes('Incomplete recording in old.a'), 'nor what is missing: ' + await text('.remarks'));
}

/* Which run was slower, and by what. */
async function testPace() {
    const tool = took => [start_(1, 0, 0, 'top'), start_(2, 10000, 1, 'tool'),
        { type: 'exit', proc: 2, t: 10000 + took, code: 0 }, { type: 'exit', proc: 1, t: 20000 + took, code: 0 }];
    const [fast, slow] = [write('fast', ['top'], tool(30000), 0), write('slow', ['top'], tool(130000), 0)];
    await open('diff', fast, slow);
    check((await text('.result')).endsWith('slow took 3.0\u00d7 as long as fast: tool +100 ms'), 'the slower run: ' + await text('.result'));
    await open('diff', slow, fast);
    check((await text('.result')).endsWith('slow took 3.0\u00d7 as long as fast: tool +100 ms'), 'the same the other way round: ' + await text('.result'));
    await open('diff', fast, write('newer', ['top'], [...tool(30000), { type: 'later', proc: 1, t: 50000 }], 0));
    check((await text('.remarks')).includes('1 unknown event skipped in newer'), 'events of a later version: ' + await text('.remarks'));
}

/* Everything in its place: the right program, run and time. */
async function testPlaces() {
    await open('diff', record('report/times.a'), record('report/times.b'));
    /* A program is thick while it was on its own. */
    same(await bars(200), [
        [0, 'a', 0, 50, 'thick'], [0, 'a', 50, 90, 'thin'], [0, 'a', 90, 200, 'thick'],
        [0, 'b', 10, 100, 'thick'], [0, 'b', 100, 190, 'thin'], [0, 'b', 190, 200, 'thick'],
        [1, 'a', 50, 90, 'thick'], [1, 'b', 100, 190, 'thick'], [2, 'b', 120, 160, 'thick']], 1, 'bars');
    /* The program that failed saw 1 to 3 itself, and the first one the others. */
    same(await marks(200), [
        [0, 'a', 20, '6'], [0, 'a', 30, '5'], [0, 'a', 40, '4 3'], [0, 'a', 65, '2'], [0, 'a', 70, '7'],
        [0, 'b', 20, '6'], [0, 'b', 30, '5'], [0, 'b', 40, '4 3'], [0, 'b', 70, '7'],
        [1, 'a', 50, '1'], [1, 'a', 66, '2 3'],
        [1, 'b', 100, '1'], [1, 'b', 110, '2'], [1, 'b', 115, '3']], 1, 'marks');
    const color = side => read(`[getComputedStyle(document.querySelector('.bar.${side}')).fill, getComputedStyle(document.querySelector('.key.${side}')).color]`);
    const [a, b] = [await color('a'), await color('b')];
    check(a[0] !== b[0] && a[1] !== b[1], 'each run has its color');
    check((await cells('.row')).map(r => r[2]).length === 3 && (await text('.row[data-program="1"] .numbers')) === '40 ms90 ms+50 ms', 'how long it took: ' + await text('.row[data-program="1"] .numbers'));

    /* It was found at the first program, but the last one failed with it. */
    const failed = await steps(1);
    check(failed.includes('67.0 | 115.0 | NODE_ENV | "test" | "production"'), 'the variable is at the program that failed: ' + failed);
    check(failed.includes('66.0 | 110.0 | ./report.txt | read | not found'), 'a program has what it saw itself: ' + failed);
    check(failed.at(-1) === '90.0 | 190.0 | exit | 0 | 1', 'and how it ended: ' + failed.at(-1));
    await choose(0);
    const top = await steps(0);
    check(top.includes('30.0 | 30.0 | ./config.json | read | not found'), 'the values are at their run: ' + top);
    check(top.includes('65.0 |  | ./report.txt | written | \u2013'), 'only one of them wrote it: ' + top);
    check(top.includes('40.0 | 40.0 | DB_PASSWORD differs, masked | "***" | "***"'), 'a password is hidden: ' + top);
    check(top.includes(' | 120.0 | retry | \u2013 | started'), 'a program that only one has started: ' + top);
    /* In the first run it was 65 ms after the start, and so 75 ms in the second. */
    const [connected, wrote] = [/:5432 \| connected/, /report\.txt \| written/].map(what => top.findIndex(s => what.test(s)));
    check(connected >= 0 && wrote === connected + 1, 'what only one did is where it would have been: ' + top);
    const isAbove = `(bar, up) => [...bar.getAttribute('d').matchAll(/M\\S+ (\\S+?)h\\S+?v(\\S+?)h/g)].every(([, y, h]) => up ? +y + +h <= 18 : +y >= 18)`;
    check(await read(`[...document.querySelectorAll('.bar')].every(bar => (${isAbove})(bar, bar.classList.contains('a')))`), 'the first run is above the second');
    check(await count('.bar.calm') === 0, 'programs with differences stand out');

    const before = await ticks();
    await drag(0.1, 0.2);
    check(await ticks() !== before, 'only a part of the time is shown');
    check(await count('.more-of') === 2, 'and dragging opens and closes nothing');
    await click('.list .go:last-child');
    check(await ticks() === before, 'a difference outside of it can be seen');
    await drag(0.1, 0.2, '.row[data-program="0"] .time');
    check(await ticks() !== before && await count('.more-of') === 2, 'the same over a program');
    await read(`[...document.querySelectorAll('.more-of[data-details="0"] .link')].find(b => b.textContent.startsWith('helper')).click()`);
    check(await ticks() === before, 'and a program outside of it: ' + await ticks() + ', not ' + before);
}

async function drag(from, to, selector = '.ruler .time') {
    const [start, stop] = [await point(selector, from), await point(selector, to)];
    await mouse('mousePressed', start, 'left');
    await mouse('mouseMoved', stop, 'left');
    await mouse('mouseReleased', stop, 'left');
    await sleep(50);
}

async function search(what) {
    await read(`document.querySelector('input[type=search]').select()`);
    await call('Input.insertText', { text: what });
    await sleep(300);
}

function write(name, argv, events, code) {
    const header = { type: 'header', format: 2, tool: '0.4.0', os: 'linux', arch: 'x64', started: '', cwd: '/', argv, watched: ['files'] };
    const file = path.join(directory, name + '.rec');
    fs.writeFileSync(file, [header, ...events, { type: 'end', events: events.length, code }].map(e => JSON.stringify(e)).join('\n') + '\n');
    return file;
}
const start_ = (proc, t, parent, ...argv) => ({ type: 'process', proc, t, parent, path: '/bin/' + argv[0], argv });

/* What is not shown must be said. */
async function testHidden() {
    await open('show', record('report/who'));
    check((await text('.remarks a')) === 'Incomplete recording', 'a warning is near the top');
    check((await text('.unseen')).includes('Statically linked: '), 'and the reason below: ' + await text('.unseen'));
    check(await count('.summary button.dim') === 1, 'only the long list is cut');
    const short = await count('.summary div');
    await click('.summary button.dim');
    check(await count('.summary div') > short && (await text('.summary button.dim')) === 'Show less', 'and all of it can be shown');
    await choose(0);
    const few = (await steps(0)).length;
    check((await text('.heads')).includes('Noise (2)'), 'a program says what is not shown: ' + await text('.heads'));
    await click('.heads input');
    check((await steps(0)).length === few + 2, 'everything can be shown');
    check(await read(`document.activeElement.dataset.key`) === 'quiet-0', 'and the focus stays');
    await click('.heads input');
    await search('zoneinfo');
    check(await count('.row') === 0 && (await text('.rows')).includes('1 more match in noise'), 'something is found all the same');
    await click('.rows .empty button');
    check(await count('.row') === 2 && await count('mark') > 0, 'and can be shown');

    await open('show', record('report/loop'));
    check((await text('.head')).includes('truncated'), 'a record can be cut short');
    await choose(1);
    check((await steps(1)).at(-1).includes('exit | not recorded'), 'then nobody knows how a program ended');

    await open('show', record('report/long'));
    check((await text('.head')).includes('3 h 5 min') && /1 h.*2 h/.test(await ticks()), 'hours are hours');
}

/* Many programs, of the same kind and not, and each inside of the one before it. */
async function testLarge() {
    const many = [start_(1, 0, 0, 'make')];
    for (let i = 2; i <= 5101; i++) many.push(start_(i, i, 1, i % 2 ? 'cc' : 'tool' + i, i + '.c'));
    await open('show', write('many', ['make'], many, 0));
    const note = '101 more processes omitted';
    check((await text('.rows')).includes(note), 'programs that are left out are counted');
    check((await text('.group .title')).startsWith('2,499 \u00d7 cc'), 'the same ones are together: ' + await text('.group .title'));
    await click('.next');
    check(await count('.row') === 800, 'the next ones can be shown');
    await search('5101.c');
    check((await text('.rows')).includes(note), 'also when nothing is found');

    const deep = Array.from({ length: 4000 }, (_, i) => start_(i + 1, i, i, 'level', i + '.sh'));
    await open('show', write('deep', ['level'], deep, 0));
    check(await count('.row') === 21 && await read('document.documentElement.scrollWidth <= innerWidth'), 'a deep tree fits');
    check(await read(`document.querySelector('.group').offsetHeight < 400`), 'however many ran at once');
    await search('3999.sh');
    check((await text('.hint')) === '1 match', 'and all of it can be found');
}

async function testGroups() {
    const made = [start_(1, 0, 0, 'make')];
    for (let i = 0; i < 6; i++) {
        made.push(start_(2 + i, 1000 * i, 1, 'cc', 'lib/z', 'src/' + 'abcdef'[i] + '.c'));
        made.push({ type: 'exit', proc: 2 + i, t: 1000 * i + 1500, code: 0 });
    }
    made.sort((a, b) => a.t - b.t);
    await open('show', write('group', ['make'], made, 0));
    check((await text('.result')).startsWith('Self time: 6 \u00d7 cc 6.5 ms (100%)'), 'they are counted together: ' + await text('.result'));
    check(await count('.row') === 2 && await count('.tile') === 6, 'and are one row');
    check((await text('.group')).includes('2 parallel'), 'that says how many ran together: ' + await text('.group'));
    const labels = await read(`[...document.querySelectorAll('.group text')].map(t => t.textContent).join()`);
    check(labels === 'a.c,b.c,c.c,d.c,e.c,f.c', 'each has the name that no other one has: ' + labels);
    check((await text('.group .numbers')) === '6.5 ms', 'time that they share counts once: ' + await text('.group .numbers'));
    await click('.group .title');
    check(await count('.row') === 8, 'it can be taken apart');
    await click('.pack .title');
    check(await count('.row') === 2, 'and put together again');
}

/* Clipboards ask the person, and there is none. */
async function testCopy() {
    await read(`window.copied = '', navigator.clipboard.writeText = text => { copied = text; return Promise.resolve(); }`);
    await open('diff', record('diff/settings.a'), record('diff/settings.b'));
    await read(`navigator.clipboard.writeText = text => { window.copied = text; return Promise.resolve(); }`);
    await click('.tools button');
    const copied = await read('window.copied');
    check(copied.includes('`node app.js`: exit 1 in settings.b, exit 0 in settings.a\n\nFirst difference: `.env` not found'), 'the result can be copied: ' + copied);
    check(copied.includes('| `./.env` | read | not found |'), 'and the differences: ' + copied);
    await open('show', write('ticks', ['x`@y`[z](w)'], [start_(1, 0, 0, 'x`@y`[z](w)')], 0));
    await read(`navigator.clipboard.writeText = text => { window.copied = text; return Promise.resolve(); }`);
    await click('.tools button');
    const ticked = await read('window.copied');
    check(ticked.includes('@y') && ticked.split('`').length === 3, 'names cannot get out of their quotes: ' + ticked);
}

async function testOneRun() {
    await open('show', record('summary/programs'));
    const rows = await count('.row');
    check(rows > 5, 'there is a row for each program');
    check((await text('.summary')).includes('Changed'), 'the page says what the command did');

    const before = await ticks();
    await drag(0.2, 0.4);
    check(await ticks() !== before, 'dragging shows a part of the time');
    await press('Escape', 27);
    check(await ticks() === before, 'Escape shows all of it');

    await press('/', 191);
    check(await read('document.activeElement.type') === 'search', '/ goes to the search');
    await call('Input.insertText', { text: 'no such thing' });
    await sleep(300);
    check(await count('.row') === 0 && (await text('.hint')) === '0 matches', 'nothing is found');
    await press('Escape', 27);
    check(await count('.row') === rows, 'Escape ends the search');

    await read(`document.querySelector('.fold[aria-expanded]:not(.leaf)').closest('.row').querySelector('.title').focus()`);
    await press('ArrowLeft', 37);
    check(await count('.row') < rows, 'the left arrow folds a program');
    await press('ArrowRight', 39);
    check(await count('.row') === rows, 'the right arrow unfolds it');
    await press('Enter', 13);
    check(await count('.more-of') === 1, 'Enter opens it');
    await press('ArrowDown', 40);
    check(await read(`[...document.querySelectorAll('.row')].indexOf(document.activeElement.closest('.row'))`) === 1, 'the down arrow goes to the next one');

    const color = await read('getComputedStyle(document.body).backgroundColor');
    await click('.tools button:last-child');
    check(await read('getComputedStyle(document.body).backgroundColor') !== color, 'there is another theme');
    await call('Emulation.setDeviceMetricsOverride', { width: 400, height: 800, deviceScaleFactor: 1, mobile: false });
    await sleep(150);
    const fits = () => read('document.documentElement.scrollWidth <= innerWidth');
    check(await fits(), 'it fits on a small screen');
    await open('diff', record('report/times.a'), record('report/times.b'));
    check(await fits(), 'and so does a comparison');
    check(await read(`[...document.querySelectorAll('.title')].every(t => t.getBoundingClientRect().width > 40)`), 'names can be read there');
    await call('Emulation.setDeviceMetricsOverride', { width: 1300, height: 900, deviceScaleFactor: 1, mobile: false });
}

async function testHostile() {
    const evil = ['</script><script>window.hacked = 1</script>', '<img src=x onerror="window.hacked = 1">',
        '"><svg onload="window.hacked = 1">', '<!--<script>', 'javascript:window.hacked=1', '@DATA@', '@SCRIPT@',
        '</style><style>body{display:none}</style>', '__proto__', '\u202egnp.exe'];
    const events = [
        { type: 'header', format: 2, tool: '0.4.0', os: evil[0], arch: evil[1], started: evil[2], cwd: '/', argv: evil, watched: ['files', 'net', 'env', 'children'] },
        { type: 'process', proc: 1, t: 0, parent: 0, path: '/' + evil[0], argv: evil, env: evil.map(e => e.replaceAll('=', '')) },
        ...evil.flatMap((e, i) => [
            { type: 'process', proc: i + 2, t: i, parent: 1, path: '/bin/' + e, argv: [e, e] },
            { type: 'file', proc: 1, t: i, op: 'write', result: 'ok', path: '$PROJECT/' + e },
            { type: 'net', proc: 1, t: i, op: 'resolve', result: 'missing', host: e },
            { type: 'env', proc: 1, t: i, name: e.replaceAll('=', ''), set: true },
            { type: 'gap', proc: 1, t: i, reason: 'protected', lost: ['files'], what: '/x/' + e },
            { type: 'exit', proc: i + 2, t: 90, code: 1 }]),
        { type: 'exit', proc: 1, t: 99, code: 0, signal: evil[1] },
    ];
    events.push({ type: 'end', events: events.length - 1, code: 0, signal: evil[1] });
    const file = path.join(directory, evil[4].replace(/\W/g, '') + '.rec');
    fs.writeFileSync(file, events.map(e => JSON.stringify(e)).join('\n') + '\n');
    await open('show', file);
    await click('.row .title');
    if (await count('.heads input')) await click('.heads input');
    for (const title of ['.group .title']) if (await count(title)) await click(title);
    check(await count('.row:not(.pack)') === evil.length + 1, 'all programs are there');
    check(await read('window.hacked') === undefined, 'names do not run as code');
    check(await count('script') === 2 && await count('img') === 0 && await count('style') === 1, 'names are no elements');
    check(await read('getComputedStyle(document.body).display') === 'block', 'names are no styles');
}

fs.rmSync(directory, { recursive: true, force: true });
fs.mkdirSync(profile, { recursive: true });
try {
    await start();
    await testComparison();
    await testAnswers();
    await testPace();
    await testPlaces();
    await testHidden();
    await testLarge();
    await testGroups();
    await testCopy();
    await testOneRun();
    await testHostile();
} catch (e) {
    check(false, e.stack);
} finally {
    socket?.close();
    const ended = child && new Promise(done => child.on('exit', done));
    child?.kill();
    await ended;
}
process.exitCode = failures ? 1 : 0;
