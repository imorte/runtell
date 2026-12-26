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

/* Opens the program in this row, or closes it, and shows one of its lists. */
async function choose(program, tab) {
    if (!(await count(`.row.open[data-program="${program}"]`))) await click(`.row[data-program="${program}"] .title`);
    await click(`[data-key="tab-${program}-${tab}"]`);
}

/* The text of each cell of a table. */
const cells = selector => read(`[...document.querySelectorAll(${JSON.stringify(selector)})].map(r => [...r.children].map(c => c.textContent))`);

/* What is drawn in the timeline, as [program, run, from, to] with times in ms. */
const drawn = (selector, end) => read(`[...document.querySelectorAll('.row')].flatMap(row => {
    const plot = row.querySelector('.plot').getBoundingClientRect(), two = row.closest('.two');
    const time = x => Math.round((x - plot.left) / plot.width * ${end});
    return [...row.querySelectorAll(${JSON.stringify(selector)})].map(e => {
        const b = e.getBoundingClientRect(), dot = e.classList.contains('dot'), middle = time((b.left + b.right) / 2);
        const lower = (b.top + b.bottom) / 2 > row.getBoundingClientRect().top + 20;
        return [+row.dataset.program, two && lower ? 'b' : 'a', dot ? middle : time(b.left), dot ? middle : time(b.right)];
    });
})`);

function same(got, wanted, within, what) {
    const near = got && got.length === wanted.length &&
        got.every((g, i) => g.every((x, k) => typeof x === 'number' ? Math.abs(x - wanted[i][k]) <= within : x === wanted[i][k]));
    check(near, `${what}: ${JSON.stringify(got)}, not ${JSON.stringify(wanted)}`);
}

async function testComparison() {
    await open('diff', record('diff/settings.a'), record('diff/settings.b'));
    check(await count('.found tbody tr') === 5, 'the first five differences are shown');
    check((await text('.found .more')).startsWith('Show all'), 'there are more');
    await click('.found .more');
    check(await count('.found tbody tr') > 5, 'all differences are shown');
    check(await count('.lane.a .span') > 0 && await count('.lane.b .span') > 0, 'both runs are in the timeline');
    check(await count('.dot') > 0, 'differences are in the timeline');
    await click('.found tr.go td');
    check(await count('.more-of') === 1, 'a difference opens its program');
    const name = await text('.found tr.go td:nth-child(2)');
    check((await text('.more-of .list')).includes(name), `${name} is in the list of the program`);
    await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 1, y: 1 });
    await mouse('mouseMoved', await point('.dot'));
    check(!(await read('document.querySelector(".tip").hidden')), 'a mark says what it is');
    await press('Escape', 27);
    check(await count('.more-of') === 0, 'Escape closes the program');

    await open('diff', record('diff/same.a'), record('diff/same.b'));
    check((await text('.found')).startsWith('No differences that matter'), 'the same twice is no difference');
    check(await count('.dot') === 0, 'and has no marks');
}

/* Everything in its place: the right program, run and time. */
async function testPlaces() {
    await open('diff', record('report/times.a'), record('report/times.b'));
    if (await count('.found .more')) await click('.found .more');
    check(await read(`document.activeElement.classList.contains('more')`), 'the button for all differences keeps the focus');
    same(await drawn('.span', 200), [[0, 'a', 0, 200], [0, 'b', 10, 200], [1, 'a', 50, 90], [1, 'b', 100, 190], [2, 'b', 120, 160]], 1.5, 'bars');
    const dots = (await drawn('.dot', 200)).sort((x, y) => x[0] - y[0] || (x[1] < y[1] ? -1 : x[1] > y[1] ? 1 : 0) || x[2] - y[2]);
    const wanted = [[0, 'a', [20, 30, 40, 41, 65, 70]], [0, 'b', [20, 30, 40, 41, 70]], [1, 'a', [50, 90]], [1, 'b', [100, 190]], [2, 'b', [120]]];
    same(dots, wanted.flatMap(([p, side, times]) => times.map(t => [p, side, t, t])), 1.5, 'marks');
    const color = side => read(`[getComputedStyle(document.querySelector('.lane.${side} .span')).color, getComputedStyle(document.querySelector('.key.${side}')).backgroundColor]`);
    const [a, b] = [await color('a'), await color('b')];
    check(a[0] === a[1] && b[0] === b[1] && a[0] !== b[0], 'each run has its color');

    const table = await cells('.found tbody tr');
    const row = name => (table.find(r => r[1] === name) || []).slice(2).join(', ');
    check(row('./config.json') === 'read, not found, node', 'the values are at their run: ' + row('./config.json'));
    check(row('./report.txt') === 'wrote, no, node', 'only one of them wrote it: ' + row('./report.txt'));
    check(row('DB_PASSWORD') === '"***", "***", node', 'a password is hidden: ' + row('DB_PASSWORD'));
    await choose(1, 'files');
    check((await cells('.more-of .list tbody tr')).join() === './report.txt,read66 ms,not found110 ms', 'a program has what it saw itself');
    await read(`document.querySelector('[data-key="tab-1-net"]').focus()`);
    await press('Enter', 13);
    check(await read(`document.activeElement.dataset.key`) === 'tab-1-net', 'a list that is chosen keeps the focus');

    const ruler = await text('.ruler .plot');
    await drag(0.1, 0.2);
    check(await text('.ruler .plot') !== ruler && await count('.row.away') > 0, 'only a part of the time is shown');
    await read(`[...document.querySelectorAll('.found tr')].find(r => r.textContent.includes('retry')).querySelector('button').click()`);
    await sleep(50);
    check(await text('.ruler .plot') === ruler, 'a difference outside of it can be seen');
}

async function drag(from, to) {
    const [start, stop] = [await point('.overview .plot', from), await point('.overview .plot', to)];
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

/* What is not shown must be said. */
async function testHidden() {
    await open('show', record('report/who'));
    check((await text('.note')).startsWith('Incomplete: Runtell could not see everything'), 'a warning is near the top');
    check((await text('.unseen')).includes('Statically linked'), 'and the reason below');
    check(await read(`document.querySelectorAll('.row[data-program="2"] .span path')[1].getAttribute('d').startsWith('M28 ')`), 'bars have steps');
    await choose(0, 'net');
    const few = await count('.more-of .list tbody tr');
    check((await text('.more-of')).includes('2 more hardly ever matter'), 'a list says what is not in it');
    await click('.check input');
    check(await count('.more-of .list tbody tr') === few + 2, 'everything can be shown');
    await click('.check input');
    await search('zoneinfo');
    check(await count('.row') === 0 && (await text('.trace')).includes('1 more program matches, but only in what hardly ever matters'), 'something is found all the same');
    await click('.trace .empty button');
    check(await count('.row') === 2 && await count('mark') === 0, 'and can be shown');

    await open('show', record('report/loop'));
    check((await text('.runs')).includes('the record was cut short'), 'a record can be cut short');
    await choose(1, 'files');
    check((await text('.facts')).includes('its end was not seen'), 'then nobody knows how a program ended');

    await open('show', record('report/long'));
    check((await text('.runs')).includes('3 h 5 min') && /1 h.*2 h/.test(await text('.ruler .plot')), 'hours are hours');

    const events = [{ type: 'header', format: 2, tool: '0.4.0', os: 'linux', arch: 'x64', started: '', cwd: '/', argv: ['make'], watched: ['files'] }];
    for (let i = 1; i <= 5101; i++) events.push({ type: 'process', proc: i, t: i, parent: i > 1 ? 1 : 0, path: '/bin/cc', argv: ['cc', i + '.c'] });
    events.push({ type: 'end', events: 5101, code: 0 });
    const file = path.join(directory, 'many.rec');
    fs.writeFileSync(file, events.map(e => JSON.stringify(e)).join('\n') + '\n');
    await open('show', file);
    const note = '101 more programs are not in this report';
    check((await text('.trace')).includes(note), 'programs that are left out are counted');
    await click('.next');
    check(await count('.row') === 800 && await read(`document.activeElement.closest('.row').dataset.program`) === '400', 'the next ones can be shown');
    await search('5101.c');
    check((await text('.trace')).includes(note), 'also when nothing is found');
}

async function testOneRun() {
    await open('show', record('summary/programs'));
    const rows = await count('.row');
    check(rows > 5, 'there is a row for each program');
    check((await text('.did')).includes('Changed'), 'the page says what the command did');

    const ruler = await text('.ruler .plot');
    await drag(0.2, 0.4);
    check(await text('.ruler .plot') !== ruler, 'dragging shows a part of the time');
    check(await read(`[...document.querySelectorAll('.clip')].every(c => getComputedStyle(c).overflow === 'hidden')`), 'bars are cut off');
    await press('Escape', 27);
    check(await text('.ruler .plot') === ruler, 'Escape shows all of it');

    await press('/', 191);
    check(await read('document.activeElement.type') === 'search', '/ goes to the search');
    await call('Input.insertText', { text: 'no such thing' });
    await sleep(300);
    check(await count('.row') === 0 && (await text('.trace')).includes('matches'), 'nothing is found');
    await press('Escape', 27);
    check(await count('.row') === rows, 'Escape ends the search');

    await read(`document.querySelector('.fold[aria-expanded]:not(.leaf)').closest('.row').querySelector('.title').focus()`);
    await press('ArrowLeft', 37);
    check(await count('.row') < rows, 'the left arrow folds a program');
    await press('ArrowRight', 39);
    check(await count('.row') === rows, 'the right arrow unfolds it');
    await press('Enter', 13);
    check(await count('.more-of') === 1, 'Enter opens it');

    const before = await read('getComputedStyle(document.body).backgroundColor');
    await click('.tools button');
    check(await read('getComputedStyle(document.body).backgroundColor') !== before, 'there is another theme');
    await call('Emulation.setDeviceMetricsOverride', { width: 400, height: 800, deviceScaleFactor: 1, mobile: false });
    await sleep(100);
    check(await read('document.documentElement.scrollWidth <= innerWidth'), 'it fits on a small screen');
    await open('diff', record('report/times.a'), record('report/times.b'));
    check(await read(`[...document.querySelectorAll('.title')].every(t => t.getBoundingClientRect().width > 40)`), 'names can be read there');
    check(await read(`[...document.querySelectorAll('.tag.diff')].every(t => t.getBoundingClientRect().right <= t.closest('.row').querySelector('.time').getBoundingClientRect().left)`), 'and nothing covers the timeline');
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
    await click('.check input');
    check(await count('.row') === evil.length + 1, 'all programs are there');
    check(await read('window.hacked') === undefined, 'names do not run as code');
    check(await count('script') === 2 && await count('img') === 0 && await count('style') === 1, 'names are no elements');
    check(await read('getComputedStyle(document.body).display') === 'block', 'names are no styles');
}

fs.rmSync(directory, { recursive: true, force: true });
fs.mkdirSync(profile, { recursive: true });
try {
    await start();
    await testComparison();
    await testPlaces();
    await testHidden();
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
