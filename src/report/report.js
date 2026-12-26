'use strict';
/*
 * Draws the report. Everything in `data` comes from records and can be anything, so it only ever
 * becomes text: no innerHTML, no attributes that could run or load something.
 *
 * First the result and the differences, then the timeline, and in it the events of each process.
 */
(() => {
const data = JSON.parse(document.getElementById('data').textContent);
const page = document.getElementById('page');
const programs = data.programs, runs = data.runs, names = data.names, two = runs.length === 2;
const sides = ['a', 'b'], letters = ['A', 'B'];

/* ---- Small helpers ---- */

const isThere = child => child !== null && child !== undefined && child !== false;

function fill(node, attributes, children) {
    for (const [key, value] of Object.entries(attributes || {})) {
        if (!isThere(value)) continue;
        if (key.startsWith('on')) node.addEventListener(key.slice(2), value);
        else node.setAttribute(key, value === true ? '' : value);
    }
    for (const child of children.flat(9)) if (isThere(child)) node.append(child);
    return node;
}
const el = (tag, attributes, ...children) =>
    fill(document.createElement(tag), attributes, children);
const svg = (tag, attributes, ...children) =>
    fill(document.createElementNS('http://www.w3.org/2000/svg', tag), attributes, children);

function duration(us) {
    if (us <= 0) return '0 ms';
    if (us < 50) return '<0.1 ms';
    if (us < 1000) return (us / 1000).toFixed(1) + ' ms';
    if (us < 999500) return (us < 9950 ? (us / 1000).toFixed(1) : Math.round(us / 1000)) + ' ms';
    if (us < 59.95e6) return (us / 1e6).toFixed(us < 9.95e6 ? 2 : 1) + ' s';
    const seconds = Math.round(us / 1e6), minutes = Math.floor(seconds / 60);
    if (minutes < 60) return `${minutes} min ${seconds % 60} s`;
    return `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

const number = n => n.toLocaleString('en');
const count = (n, one, many) => number(n) + ' ' + (n === 1 ? one : many || one + 's');
const cut = (text, most) =>
    text.length > most ? text.slice(0, most - 1).trimEnd() + '\u2026' : text;
const code = text => el('span', {class: 'code'}, text);
const key = i => el('b', {class: 'key ' + sides[i]}, letters[i]);
const strip = path => path.replace(/^\.\/(?=.)/, '');
const baseOf = path => path.replace(/^.*\/(?=[^/])/, '');
const listOf = items => items.map((x, i) => [i ? ', ' : '', x]);

/* The end of a path tells more than its beginning. */
function shortPath(path, most) {
    const parts = strip(path).split('/');
    while (parts.length > 2 && parts.join('/').length > most) {
        parts.splice(0, parts[0] === '\u2026' ? 2 : 1, '\u2026');
    }
    return parts.join('/');
}

/* ---- Words ---- */

/* The runs go by the names of their records, if those can stand in a sentence. */
const bare = runs.map(r => r.name.replace(/\.rec$/, ''));
const canSay = bare[0] !== bare[1] && bare.every(n => /^\w[\w .-]{0,19}$/.test(n));
const called = canSay ? bare : letters;
const named = text => text.replace(/\bin ([AB])\b/g, (_, l) => 'in ' + called[letters.indexOf(l)]);

/* What did not work. The words are those of the program. */
const BAD = new Set([
    'not found', 'not allowed', 'no access', 'failed', 'refused by', 'no answer from',
    'no way to', 'not set', 'no such host', 'no such socket', 'already in use', 'cannot listen',
    'lookup failed',
]);
const isBad = word =>
    Boolean(word) && (BAD.has(word) || /^(exit code (?!0$)|killed by )/.test(word));

/* In the terminal a name follows the word. Here both are cells of a table. */
const TERMS = new Map([
    ['wrote', 'written'], ['there', 'exists'], ['maybe changed', 'opened for writing'],
    ['written and deleted', 'written, deleted'], ['not allowed', 'permission denied'],
    ['connected to', 'connected'], ['refused by', 'refused'], ['no answer from', 'timeout'],
    ['no way to', 'unreachable'], ['sent to', 'sent'], ['listened on', 'listening'],
    ['looked up', 'resolved'], ['tried', 'pending'], ['already in use', 'port in use'],
    ['set by a program of the run itself', 'set in the run'], ['set from outside', 'inherited'],
]);
const term = word =>
    TERMS.get(word) || word.replace(/^exit code /, 'exit ').replace(/^killed by /, '')
        .replace(/^started by way of /, 'via ');

/* Other values are paths, arguments and the like. */
const value = text => /["/\\=]|^-/.test(text) ? code(text) : text;

const NOISE = [
    [/^files? of tools$/, 'tool file'], [/^files? in caches$/, 'cache file'],
    [/^files? only looked for in one run$/, 'file lookup'],
    [/^arguments? that looks? random$/, 'random argument'],
    [/^cache files? maybe changed$/, 'cache file opened for writing',
        'cache files opened for writing'],
    [/^places? where nothing was found$/, 'failed lookup'],
    [/^director(y|ies) listed$/, 'directory listing'], [/^files? only checked$/, 'file check'],
    [/^harmless programs? not watched$/, 'harmless program not recorded',
        'harmless programs not recorded'],
    [/^common variables? looked up$/, 'common variable'],
    [/^variables? read (together|all)/, 'variable read in bulk', 'variables read in bulk'],
    [/^hosts? looked up only$/, 'host only resolved', 'hosts only resolved'],
    [/^name servers? asked$/, 'DNS server'], [/^services? of the system used$/, 'system service'],
    [/^connections? of/, 'self-connection'],
];
function noise(item) {
    const [, n, what] = item.match(/^(\d+) (.*)$/) || [], known = NOISE.find(k => k[0].test(what));
    return known ? count(+n, known[1], known[2]) : item;
}

const GAPS = new Map([
    ['The system does not allow watching', 'Protected by the system'],
    ['Statically linked, so library calls are invisible', 'Statically linked'],
    ['Built for another processor architecture', 'Other CPU architecture'],
    ['Runtell could not get into', 'Injection failed'],
    ['Tracing system calls is not available for', 'No system call tracing'],
    ['Events were lost on the way from', 'Events lost'],
    ['Still running, so what it does from now on is unknown', 'Still running at the end'],
]);
function gap(line) {
    const at = line.indexOf(': '), known = GAPS.get(line.slice(0, at));
    if (known) return known + line.slice(at);
    return line.replace(/^How (\d+ process(es)?) started$/, 'Start of $1')
        .replace(': Runtell does not watch this here yet', ': not watched');
}

const PROCESSES = 'What programs did';
const SECTIONS = new Map(two ? [
    ['Settings', 'Config'], ['Environment variables', 'Env'], ['Programs', 'Executable'],
    ['Libraries', 'Library'], ['Files', 'File'], ['Changed', 'File'], ['Other files read', 'File'],
    [PROCESSES, 'Process'],
] : [
    ['Opened for writing, maybe changed', 'Opened for writing'], ['Configuration read', 'Config'],
    ['Environment variables', 'Env'], ['Looked for, but not found', 'Not found'],
    ['Not allowed', 'Permission denied'], ['Checked for access, but has none', 'No access'],
    ['Failed for another reason', 'Failed'], ['Other files read', 'Read'],
]);
const sectionOf = f => SECTIONS.get(f.section) || f.section;

/* ---- Programs ---- */

const SHELLS = /^(sh|bash|dash|zsh|cmd(\.exe)?)$/;
const end = Math.max(1, data.end);

programs.forEach((p, i) => {
    p.i = i;
    p.kids = [];
    p.marks = []; /* differences that this program has to do with */
    p.parent = p.up < 0 ? null : programs[p.up];
    if (p.parent) p.parent.kids.push(p);
    p.command = (p.runs.find(Boolean) || {}).command || p.name;
    p.only = two && !(p.runs[0] && p.runs[1]) ? (p.runs[0] ? 0 : 1) : -1;
    /* It was cut, but the end tells more than the middle. */
    if (p.args.endsWith('...')) p.args = p.command.replace(/^("[^"]*"|\S+)\s*/, '');
    /* People call it `npm test`, not `node /usr/bin/npm test`. */
    const script = /^\/\S*\/bin\/([\w.-]+)(?: (.*))?$/.exec(p.args);
    if (script) {
        p.name = script[1];
        p.args = script[2] || '';
    }
});

/* Programs of the same shape have the same name, and have started programs of the same shapes. */
const shapes = new Map();
for (const p of [...programs].reverse()) {
    const own = [p.name, p.only, ...[...new Set(p.kids.map(k => k.shape))].sort()].join('\n');
    if (!shapes.has(own)) shapes.set(own, shapes.size);
    p.shape = shapes.get(own);
    p.size = p.kids.reduce((n, k) => n + k.size, 1); /* with all below it */
}

function below(p) {
    const list = [p];
    for (const one of list) list.push(...one.kids);
    return list;
}

/*
 * Thirty compilers are told apart by one word of their command, and that is far behind. So where
 * a program ran many times, only the word that no other one has is shown.
 */
const sameName = new Map();
for (const p of programs) {
    if (!sameName.has(p.name)) sameName.set(p.name, []);
    sameName.get(p.name).push(p);
}
const wordsOf = p => new Set(p.command.split(/\s+/).map(w =>
    w.replace(/^["']+|["';]+$/g, '').replace(/^\$PROJECT\//, './')));
for (const list of sameName.values()) {
    if (list.length < 4) continue;
    const users = new Map(), words = list.map(wordsOf);
    for (const set of words) for (const w of set) users.set(w, (users.get(w) || 0) + 1);
    list.forEach((p, i) => {
        const own = [...words[i]]
            .filter(w => users.get(w) === 1 && /[./]/.test(w) && !/^[-$]/.test(w));
        const shorter = (x, y) => baseOf(x).length - baseOf(y).length || x.length - y.length;
        p.own = own.sort(shorter)[0];
    });
}
const title = p => p.name + (p.own ? ' \u2026 ' + p.own : p.args ? ' ' + p.args : '');

/* What it has started in one run. The other one can have a shell in between that this one lacks. */
function startedBy(p, i) {
    const list = [], waiting = [...p.kids];
    for (const k of waiting) {
        if (k.runs[i]) list.push(k);
        else waiting.push(...k.kids);
    }
    return list;
}

const took = (p, i) => p.runs[i] ? p.runs[i].end - p.runs[i].start : 0;

/*
 * [from, to, on its own]. It is not while a program that it has started is running: what it did
 * then nobody knows, and mostly it waited.
 */
function parts(p, i) {
    p.parts = p.parts || [];
    if (p.parts[i]) return p.parts[i];
    const {start, end: stop} = p.runs[i], list = [];
    const inside = startedBy(p, i).map(k => k.runs[i]).sort((x, y) => x.start - y.start);
    let at = start;
    for (const k of inside) {
        const from = Math.max(at, Math.min(stop, k.start)), to = Math.min(stop, k.end);
        if (from > at) list.push([at, from, true]);
        if (to > from) list.push([from, to, false]);
        at = Math.max(at, from, to);
    }
    if (at < stop || !list.length) list.push([at, stop, true]);
    p.parts[i] = list;
    return list;
}
const onItsOwn = (p, i) =>
    parts(p, i).reduce((sum, [from, to, own]) => sum + (own ? to - from : 0), 0);

/* In a single run the programs with the most time have a color, like the services in a trace. */
const colors = new Map();
if (!two) {
    const sums = [...sameName].map(([name, list]) =>
        [name, list.reduce((sum, p) => sum + onItsOwn(p, 0), 0)]);
    sums.sort((x, y) => y[1] - x[1]).slice(0, 5).forEach(([name], i) => colors.set(name, i + 1));
}

/* ---- What failed, and what was different before ---- */

/* The run that failed, or -1 if it was none or both. */
const failed = runs.map(r => Boolean(r.result) && r.bad);
const worse = failed[0] === Boolean(failed[1]) ? -1 : failed[0] ? 0 : 1;
/* Sentences are about one run, and mention the other one. */
const here = two ? (worse < 0 ? 1 : worse) : 0, other = 1 - here;

/* The program that failed. Those above it have only passed that on. */
const culprit = (() => {
    if (worse < 0 || !programs.length) return null;
    const isNew = p => p.runs[worse].bad && !(p.runs[other] && p.runs[other].bad);
    for (let p = programs[0]; ;) {
        const list = p.runs[worse] ? startedBy(p, worse) : [], run = k => k.runs[worse];
        const last = list.filter(isNew).sort((x, y) => run(y).end - run(x).end)[0];
        const goesOn = last && list.some(k => run(k).start > run(last).end);
        if (!last || goesOn) return p.runs[worse] && p.runs[worse].bad ? p : null;
        p = last;
    }
})();
const isAbove = p => {
    for (let k = culprit && culprit.parent; k; k = k.parent) if (k === p) return true;
    return false;
};

/* When it was in one run. If only the other one did it, about when it would have been. */
function timeIn(i, {p, at}) {
    if (isThere(at[i])) return at[i];
    if (!isThere(at[1 - i])) return null;
    const both = p.runs[0] && p.runs[1];
    return both ? at[1 - i] - p.runs[1 - i].start + p.runs[i].start : at[1 - i];
}

const ranOnce = f => /^ran only/.test(f.what || '');
const isExit = f => f.section === PROCESSES && /^(exit code|killed by)/.test(f.a || f.b || '');

/* Some sentences fit into the table as a word and what each of the runs had. */
function simplify(f) {
    const each = /^(\D*?):? (\d.*) in A, (\d.*) in B$/.exec(f.what || '');
    const asked = /^looked for only in ([AB]), not found$/.exec(f.what || '');
    if (each) Object.assign(f, {word: each[1], a: each[2], b: each[3]});
    if (asked) Object.assign(f, {what: undefined, [asked[1].toLowerCase()]: 'not found'});
    return f;
}

/* How the culprit ended is no difference among others, but where they lead to. */
const differences = !two ? [] :
    data.findings.map(simplify).filter(f => !(culprit && isExit(f) && f.program === culprit.i));
const ending = run => run ? run.result || 'not recorded' : 'not run';
const finish = !two || !culprit ? null : {
    name: title(culprit), section: PROCESSES, no: 'exit', program: culprit.i,
    a: ending(culprit.runs[0]), b: ending(culprit.runs[1]),
    at: culprit.runs.map(r => r ? r.end : null),
};
if (finish) finish.place = {f: finish, p: culprit, at: finish.at};

/*
 * A difference is at the program where it was found, and at all others that have seen it: the last
 * one that asked for a variable can be the one that fails.
 */
const lists = p => [p.files, p.net, p.vars];
/* A mark is {f, p, at, words}. The words are only there if that program has seen something else. */
const wordsAt = m => m.words || [m.f.a, m.f.b];
const kindOf = f => ({'Network': 1, 'Environment variables': 2, [PROCESSES]: 3})[f.section] || 0;
const byName = [new Map(), new Map(), new Map(), new Map()];
for (const f of differences) {
    const p = programs[f.program];
    byName[kindOf(f)].set(f.name, f);
    if (!p) continue;
    f.place = {f, p, at: f.at};
    p.marks.push(f.place);
    /* To start another program is what its parent did. */
    if (culprit && ranOnce(f) && p.parent === culprit) {
        culprit.marks.push({f, p: culprit, at: f.at});
    }
}
for (const p of two ? programs : []) {
    lists(p).forEach((list, kind) => list.forEach(([name, , a, atA, b, atB]) => {
        const f = byName[kind].get(names[name]);
        if (!f || f.program === p.i || p.only >= 0 || (f.what ? a < 0 || b < 0 : a === b)) return;
        p.marks.push({f, p, at: [a < 0 ? null : atA, b < 0 ? null : atB],
                      words: f.what ? undefined : [names[a], names[b]]});
    }));
}

/*
 * First what was different in the culprit before it failed, in the order in which it came. If
 * there is nothing, then in those above it.
 */
const before = list => list.flatMap(p => p.marks).map(m => [timeIn(worse, m), m])
    .filter(([time]) => time !== null && time <= culprit.runs[worse].end)
    .sort((x, y) => x[0] - y[0]).map(([, m]) => m);
const above = programs.filter(isAbove);
const nearest = !culprit ? [] : [[culprit], above].map(before).find(list => list.length) || [];
const near = [...new Set(nearest.map(m => m.f))];
for (const m of [...nearest].reverse()) m.f.place = m;
const ordered = [...new Set([...near, ...differences])];
ordered.forEach((f, i) => { f.no = i + 1; });
const stops = finish ? [...ordered, finish] : ordered;

/* What must stay in sight, and all that lead to it. */
for (const p of [...programs].reverse()) {
    p.hot = p.hot || p === culprit || p.marks.some(m => m.f.program === p.i && !ranOnce(m.f));
    if (p.hot && p.parent) p.parent.hot = true;
}

/* Red is only for what did not work in the run that failed. */
const isWrong = (words, i) => worse === i && isBad(words[i]) && !isBad(words[1 - i]);
const placeAt = f => f.place || {f};

/* ---- Many of the same ---- */

const MANY = 4;
const startOf = p => Math.min(...p.runs.filter(Boolean).map(r => r.start));

/* What a program has started. Those of the same shape are together. */
function entriesOf(p) {
    const alike = new Map(), list = [];
    for (const k of p.kids) {
        const id = k.hot ? 'program ' + k.i : k.shape;
        if (!alike.has(id)) alike.set(id, []);
        alike.get(id).push(k);
    }
    for (const units of alike.values()) {
        if (units.length < MANY) list.push(...units.map(k => ({p: k, start: startOf(k)})));
        else list.push({group: makeGroup(units), start: startOf(units[0])});
    }
    return list.sort((x, y) => x.start - y.start);
}

/* A shell only starts what matters. */
function mainOf(p) {
    while (SHELLS.test(p.name) && p.kids.length) p = p.kids[0];
    return p;
}

function makeGroup(units) {
    const g = {units, id: 'group-' + units[0].i, name: mainOf(units[0]).name, only: units[0].only};
    g.kinds = [...new Set(below(units[0]).map(p => p.name))];
    /* As many lanes as ran at the same time: [unit, lane] for each run. */
    g.lanes = runs.map((_, i) => {
        const free = [], used = units.filter(k => k.runs[i]);
        return used.sort((x, y) => x.runs[i].start - y.runs[i].start).map(k => {
            const {start, end: stop} = k.runs[i];
            let lane = free.findIndex(t => t <= start);
            if (lane < 0) lane = free.length;
            free[lane] = stop;
            return [k, lane];
        });
    });
    g.high = g.lanes.map(list => list.reduce((most, [, lane]) => Math.max(most, lane + 1), 0));
    for (const k of units) {
        k.group = g;
        k.label = baseOf(mainOf(k).own || '').replace(/\.o$/, '');
    }
    return g;
}

/* The time in which at least one of them ran. Added up it would be more than the command took. */
function groupTook(g, i) {
    let sum = 0, until = 0;
    for (const [k] of g.lanes[i]) {
        const {start, end: stop} = k.runs[i];
        sum += Math.max(0, stop - Math.max(until, start));
        until = Math.max(until, stop);
    }
    return sum;
}

for (const p of programs) p.entries = entriesOf(p);

/* ---- State ---- */

const MOST_ROWS = 400; /* at once */
const MOST_STEPS = 200;
const state = {
    from: 0, to: end,    /* what part of the time is shown */
    query: '',
    quiet: false,        /* also the noise */
    all: false,          /* all differences */
    chosen: null,        /* the difference that was gone to */
    open: new Set(culprit ? [culprit.i] : []),
    folded: new Set(programs.filter(p => p.only >= 0 && p.kids.length && !p.hot).map(p => p.i)),
    apart: new Set(),    /* groups */
    rows: MOST_ROWS, steps: MOST_STEPS,
};

/* Which names have what was searched for. */
let found = null, lower = null;
function find(query) {
    state.query = query;
    if (!lower) lower = names.map(n => n.toLowerCase());
    found = query ? lower.map(n => n.includes(query)) : null;
}

/* Why a program is found, or null. */
function match(p, all) {
    if (title(p).toLowerCase().includes(state.query)) return {};
    for (const list of lists(p)) {
        for (const entry of list) if ((all || entry[1]) && found[entry[0]]) return {entry};
    }
    return p.command.toLowerCase().includes(state.query) ? {command: true} : null;
}

/* What was searched for stands out. */
function marked(text) {
    const at = state.query ? text.toLowerCase().indexOf(state.query) : -1;
    if (at < 0) return [text];
    const after = at + state.query.length;
    return [text.slice(0, at), el('mark', null, text.slice(at, after)), text.slice(after)];
}

/* ---- Head ---- */

const root = document.documentElement;
const isDark = () => root.dataset.theme ? root.dataset.theme === 'dark'
                                        : matchMedia('(prefers-color-scheme: dark)').matches;
const systems = new Map([['macos', 'macOS'], ['linux', 'Linux'], ['windows', 'Windows']]);

const dateOf = r => r.started.replace('T', ' ').replace(/(:\d\d)?Z$/, ' UTC');

function head() {
    const commands = [...new Set(runs.map(r => r.command))].join('  /  ');
    const switcher = el('button', {class: 'plain', onclick: () => {
        root.dataset.theme = isDark() ? 'light' : 'dark';
    }}, 'Theme');
    const copier = el('button', {class: 'plain', onclick: () => copy(copier)}, 'Copy');
    const result = r => !r.result ? el('td', {class: 'bad'}, 'truncated')
        : el('td', {class: r.bad ? 'bad' : null}, term(r.result));
    return el('header', {class: 'head'}, el('h1', {class: 'code'}, commands),
        el('span', {class: 'tools'}, copier, ' ', switcher),
        el('table', {class: 'runs'}, el('tbody', null, runs.map((r, i) => el('tr', null,
            two ? el('td', null, key(i)) : null, el('td', {class: 'code'}, r.name), result(r),
            el('td', {class: 'num'}, duration(r.took)),
            el('td', {class: 'dim'}, `${systems.get(r.os) || r.os} ${r.arch}`),
            el('td', {class: 'dim num'}, dateOf(r)))))));
}

/* ---- The result ---- */

/* A difference in a few words. */
function brief(f) {
    const name = code(cut(strip(f.name), 70)), words = wordsAt(placeAt(f));
    const mine = words[here], theirs = words[other], where = called[mine ? here : other];
    if (/^other contents/.test(f.what || '')) return [name, ' content differs'];
    if (f.what) return [name, ' ', named(f.what)];
    if (mine === theirs) return [name, ' differs (masked)'];
    if (!mine || !theirs) return [name, ` ${term(mine || theirs)} only in ${where}`];
    if (isBad(mine)) return [name, ` ${term(mine)} in ${called[here]}`];
    return [name, ': ', value(term(theirs)), ` in ${called[other]}, `,
            value(term(mine)), ` in ${called[here]}`];
}

/* Who used the time: at every moment those that are on their own share it. Longest first. */
function shares(i) {
    const moments = [], sums = new Map(), busy = new Map();
    const isMany = p => sameName.get(p.name).length >= MANY;
    for (const p of programs) {
        const id = isMany(p) ? p.name : title(p);
        for (const [from, to, own] of p.runs[i] ? parts(p, i) : []) {
            if (own) moments.push([from, 1, id], [to, -1, id]);
        }
    }
    moments.sort((x, y) => x[0] - y[0] || x[1] - y[1]);
    let last = 0, all = 0;
    for (const [time, step, id] of moments) {
        if (all > 0 && time > last) {
            for (const [name, n] of busy) {
                sums.set(name, (sums.get(name) || 0) + (time - last) * n / all);
            }
        }
        last = time;
        all += step;
        const n = (busy.get(id) || 0) + step;
        if (n) busy.set(id, n); else busy.delete(id);
    }
    return [...sums].map(([name, time]) => {
        const times = (sameName.get(name) || []).filter(p => p.runs[i]).length;
        const shown = times > 1 ? `${number(times)} \u00d7 ${name}` : cut(name, 40);
        return {name, time, shown: code(shown)};
    }).sort((x, y) => y.time - x.time);
}

const outcome = run => run ? run.result ? term(run.result) : 'no exit recorded' : 'not run';

/* What failed, and what came before it. Only the order is known, not the cause. */
function verdict() {
    if (!culprit) {
        const isSame = two && !differences.length && !data.more;
        return [isSame ? ['No differences'] : null, two ? pace() : selfTimes()];
    }
    const name = p => code(cut(title(p), 80)), failure = culprit.runs[worse];
    if (!two) {
        const missed = lists(culprit).flat()
            .filter(e => e[1] && isBad(names[e[2]]) && e[3] <= failure.end)
            .sort((x, y) => y[3] - x[3])[0];
        return [[name(culprit), ': ', outcome(failure)],
                missed && ['Last unsuccessful call: ', code(strip(names[missed[0]])),
                           ` ${term(names[missed[2]])}, ${duration(failure.end - missed[3])}`,
                           ' before exit'], selfTimes()];
    }
    const title_ = [name(culprit), `: ${outcome(failure)} in ${called[worse]}, `,
                    `${outcome(culprit.runs[other])} in ${called[other]}`];
    if (!near.length) {
        return [title_, ordered.length ? 'No earlier difference in this process'
                                       : 'No other differences'];
    }
    const {place} = near[0], ahead = duration(failure.end - timeIn(worse, place));
    return [title_, ['First difference: ', brief(near[0]),
                     place.p === culprit ? '' : [' (', name(place.p), ')'],
                     `, ${ahead} before exit`]];
}

const partOf = time => Math.min(100, Math.round(time / Math.max(1, runs[0].took) * 100));

function selfTimes() {
    const list = shares(0).slice(0, 4).filter((s, i) => !i || partOf(s.time) >= 2);
    if (!list.length) return null;
    return ['Self time: ', listOf(list.map(s =>
        [s.shown, ` ${duration(s.time)} (${partOf(s.time)}%)`]))];
}

const change = us =>
    Math.abs(us) < 1000 ? '0' : (us > 0 ? '+' : '\u2212') + duration(Math.abs(us));

/* Which run was slower, and which processes made it so. */
function pace() {
    const took_ = runs.map(r => r.took), slow = took_[1] > took_[0] ? 1 : 0;
    const [more, less] = [took_[slow], took_[1 - slow]], ratio = more / Math.max(1, less);
    if (more - less < 1000) return null;
    const before = new Map(shares(1 - slow).map(s => [s.name, s.time]));
    const moved = shares(slow).map(s => ({...s, time: s.time - (before.get(s.name) || 0)}))
        .filter(s => Math.abs(s.time) > Math.max(5000, less * .03))
        .sort((x, y) => Math.abs(y.time) - Math.abs(x.time)).slice(0, 3);
    return [`${called[slow]} took ` + (ratio >= 2 ? `${ratio.toFixed(1)}\u00d7 as long as `
                                                  : `${duration(more - less)} longer than `),
            called[1 - slow], moved.length ? ': ' : '',
            listOf(moved.map(s => [s.shown, ' ' + change(s.time)]))];
}

/* ---- Differences ---- */

/* What one of the runs had, in a few words. */
function half(f, i, words = wordsAt(placeAt(f))) {
    if (ranOnce(f)) {
        const [, end_] = f.what.split(' -> ');
        const ran = f.what.includes('in ' + letters[i]);
        return !ran ? '\u2013' : end_ ? 'run, ' + term(end_) : 'run';
    }
    if (f.what && !f.word) return '';
    return words[i] ? (f.word === 'wrote' ? 'written: ' : '') + term(words[i]) : '\u2013';
}
/* What the two values are of. */
const noteOn = f => /^other contents/.test(f.what || '') ? 'content differs'
    : f.a && f.a === f.b ? 'differs, masked'
    : f.what && !f.word && !ranOnce(f) ? named(f.what) : '';

const FIRST = 10, OMITTED = 'omitted (report size limit)';
const headsOf = () => runs.map((_, i) => el('th', null, key(i), canSay ? ' ' + called[i] : ''));

function differencesTable() {
    const isTimed = near.length > 0, list = state.all ? stops : stops.slice(0, FIRST);
    const box = el('section', {class: 'found'}), total = number(stops.length + (data.more || 0));
    box.append(el('h2', null, 'Differences ', el('span', {class: 'dim'}, total)),
        el('table', {class: 'list'}, el('thead', null, el('tr', null,
            el('th'), el('th', null, 'Type'), el('th', null, 'Name'), headsOf(),
            el('th', null, 'Process'),
            isTimed ? el('th', {class: 'num'}, 'Before exit') : null)),
        el('tbody', null, list.map((f, i) => differenceRow(f, list[i - 1], isTimed)))));
    if (stops.length > FIRST) {
        box.append(el('button', {class: 'wide', onclick: () => {
            state.all = !state.all;
            const next = differencesTable();
            box.replaceWith(next);
            next.querySelector('.wide').focus({preventScroll: true});
        }}, state.all ? `Show first ${FIRST}` : `Show all ${number(stops.length)}`));
    }
    if (data.more) box.append(el('p', {class: 'dim'}, `${number(data.more)} more ${OMITTED}`));
    return box;
}

function differenceRow(f, previous, isTimed) {
    const isEnd = f === finish, p = isEnd ? culprit : programs[f.program], note = noteOn(f);
    /* If the process that failed has seen it, then as that one did. */
    const place = isEnd ? null : near.includes(f) ? f.place : p && {f, p, at: f.at};
    const words = place ? wordsAt(place) : [f.a, f.b];
    const isBadAt = i => isEnd ? culprit.runs[i] && culprit.runs[i].bad : isWrong(words, i);
    const type = previous && sectionOf(previous) === sectionOf(f) ? '' : sectionOf(f);
    const time = isTimed && near.includes(f)
        ? duration(culprit.runs[worse].end - timeIn(worse, f.place)) : '';
    return el('tr', {class: p ? 'go' : null, 'data-no': f.no,
                     onclick: () => place ? go(f, place.p) : go(f)},
        el('td', {class: 'num dim'}, isEnd ? '' : f.no),
        el('td', {class: 'dim type'}, type),
        el('td', null, p ? el('button', {class: 'code'}, f.name) : code(f.name),
           f.times ? ` \u00d7${f.times}` : '',
           note ? el('span', {class: 'dim'}, ' ' + note) : null),
        [0, 1].map(i => el('td', {class: isBadAt(i) ? 'bad' : null}, value(half(f, i, words)))),
        el('td', {class: 'code dim'}, place ? cut(title(place.p), 40) : ''),
        isTimed ? el('td', {class: 'num dim'}, time) : null);
}

/* ---- What a single run did: the same as the text of `runtell show` ---- */

const EACH = 6;

function summaryTable() {
    const kinds = new Map(), body = el('tbody');
    for (const s of data.summary) {
        if (!kinds.has(s.section)) kinds.set(s.section, []);
        kinds.get(s.section).push(s);
    }
    for (const list of kinds.values()) {
        const cell = el('td'), fillCell = all => {
            cell.replaceChildren(...list.slice(0, all ? list.length : EACH).map(action));
            if (list.length <= EACH) return;
            cell.append(el('button', {class: 'dim', onclick: () => {
                fillCell(!all);
                cell.lastChild.focus({preventScroll: true});
            }}, all ? 'Show less' : `Show ${number(list.length - EACH)} more`));
        };
        fillCell(false);
        body.append(el('tr', null, el('th', null, sectionOf(list[0])), cell));
    }
    return el('section', {class: 'found'}, el('h2', null, 'Summary'),
              el('table', {class: 'summary'}, body));
}

function action(s) {
    const can = s.program >= 0, place = can && {f: s, p: programs[s.program], at: s.at};
    const name = el(can ? 'button' : 'span', {class: can ? 'code' : null,
                                              onclick: can && (() => go({...s, place}))}, s.name);
    if (!s.what) return el('div', null, name);
    const isWrong_ = runs[0].bad && isBad(s.what);
    return el('div', null, el('span', {class: isWrong_ ? 'bad' : 'dim'}, term(s.what)), ' ', name);
}

/* ---- What the lists leave out ---- */

function remarks() {
    const list = [], blind = [0, 1].filter(i => data.gaps[i] && data.gaps[i].length);
    if (two && (runs[0].os !== runs[1].os || runs[0].arch !== runs[1].arch)) {
        list.push('Different systems: system programs, libraries and files are not compared');
    }
    if (data.contents === false) {
        list.push('File contents are not compared: missing in at least one record');
    }
    runs.forEach((r, i) => {
        if (!r.skipped) return;
        const where = two ? ` in ${called[i]}` : '';
        list.push(`${count(r.skipped, 'unknown event')} skipped${where} (from a newer Runtell)`);
    });
    if (blind.length) {
        const where = two ? ' in ' + blind.map(i => called[i]).join(' and ') : '';
        list.push(el('a', {href: '#unseen'}, `Incomplete recording${where}`));
    }
    if (data.left) list.push('Hidden as noise: ' + data.left.split(', ').map(noise).join(', '));
    if (!list.length) return null;
    return el('div', {class: 'remarks dim'}, list.map(text => el('p', null, text)));
}

function result() {
    const [title_, ...lines] = verdict().filter((x, i) => !i || x);
    const what = title_ && el('p', {class: 'verdict'}, title_);
    const plain = what ? what.textContent : two ? count(ordered.length, 'difference') : '';
    document.title = [cut(runs[0].command, 60), cut(plain, 80), 'Runtell'].filter(Boolean)
        .join(' - ');
    const top = el('section', {class: 'result'}, what, lines.map(l => el('p', null, l)));
    return [top.firstChild && top,
            !two ? summaryTable() : stops.length ? differencesTable() : null, remarks()];
}

/* ---- As text ---- */

/* In Markdown a name could be anything, too, such as a link. So names are code. */
const asCode = text => '`' + text.replace(/`/g, "'") + '`';
const plainly = text => /^[\w ,\u2013-]*$/.test(text) ? text : asCode(text);
const markdown = node => [...node.childNodes].map(c => c.nodeType === 3 ? c.data
    : c.classList.contains('code') ? asCode(c.textContent) : markdown(c)).join('');

function asText() {
    const cell = text => plainly(text).replace(/\|/g, '\\|');
    const text = verdict().filter(Boolean).map(line => markdown(el('span', null, line)));
    const lines = [asCode(runs.map(r => r.command)[0]), '', ...text.flatMap(line => [line, ''])];
    if (stops.length) {
        lines.push(`| | ${cell(called[0])} | ${cell(called[1])} |`, '| --- | --- | --- |');
        for (const f of stops.slice(0, 20)) {
            const note = noteOn(f), name = asCode(f.name).replace(/\|/g, '\\|');
            const values_ = [0, 1].map(i => cell(half(f, i))).join(' | ');
            lines.push(`| ${name}${note ? ' ' + plainly(note) : ''} | ${values_} |`);
        }
        if (stops.length > 20) lines.push('', `and ${number(stops.length - 20)} more`);
        lines.push('');
    }
    lines.push(`Runtell ${data.tool}`);
    return lines.join('\n');
}

async function copy(button) {
    const before = button.textContent;
    let done = false;
    try {
        await navigator.clipboard.writeText(asText());
        done = true;
    } catch { /* The browser does not allow it. */ }
    button.textContent = done ? 'Copied' : 'Not allowed';
    setTimeout(() => { button.textContent = before; }, 1500);
}

/* ---- Time ---- */

const ruler = el('div', {class: 'time', title: 'Drag to zoom'}), rows = el('div', {class: 'rows'});
const tip = el('div', {class: 'tip', hidden: true, role: 'tooltip'});
const now = el('div', {class: 'now', hidden: true});
let width = 600;
const x = time => (time - state.from) / (state.to - state.from) * width;
const isAway = run => !run || run.end < state.from || run.start > state.to;
const isInside = time => isThere(time) && time >= state.from && time <= state.to;

function zoom(from, to) {
    const least = end / 5000, middle = (from + to) / 2;
    if (to - from < least) [from, to] = [middle - least / 2, middle + least / 2];
    state.from = Math.max(0, Math.min(from, end - least));
    state.to = Math.min(end, Math.max(to, state.from + least));
}

/* From a quarter of a minute to a day people do not count in tens. */
const TICKS = [15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400]
    .map(s => s * 1e6);

function ticks() {
    const most = Math.max(2, Math.min(8, Math.floor(width / 110))), list = [];
    const rough = (state.to - state.from) / most, power = 10 ** Math.floor(Math.log10(rough));
    const step = rough > 10e6 && TICKS.find(n => n >= rough) ||
                 [1, 2, 5, 10].map(n => n * power).find(n => n >= rough);
    for (let n = Math.ceil(state.from / step); n * step < state.to; n++) list.push(n * step);
    return {list, step};
}

/* All in the same unit, and exact enough to tell them apart. */
function tickName(time, step) {
    const digits = unit => Math.max(0, Math.ceil(Math.log10(unit / step) - 1e-9));
    if (!time) return '0';
    if (state.to < 120e6) {
        const unit = state.to < 1e6 ? 1000 : 1e6;
        return (time / unit).toFixed(digits(unit)) + (unit === 1000 ? ' ms' : ' s');
    }
    const minutes = Math.floor(time / 60e6 + 1e-9), hours = Math.floor(minutes / 60);
    const seconds = Math.max(0, time / 1e6 - minutes * 60).toFixed(digits(1e6));
    return [hours && hours + ' h', minutes % 60 && minutes % 60 + ' min',
            step < 60e6 && seconds + ' s'].filter(Boolean).join(' ');
}

const at = (node, left) => { node.style.left = left + 'px'; return node; };

function drawRuler({list, step}) {
    const failure = culprit ? culprit.runs[worse].end : null;
    const flag = isInside(failure) ? x(failure) : null;
    const isFree = left =>
        left < width - 40 && (flag === null || left < flag - 110 || left > flag + 62);
    ruler.replaceChildren(...list.map(t =>
        at(el('span', {class: 'tick'}, isFree(x(t)) ? tickName(t, step) : '\u200b'), x(t))), now);
    const lines = list.map(t => at(el('i'), x(t)));
    if (flag !== null) {
        const text = (two ? letters[worse] + ' ' : '') + outcome(culprit.runs[worse]);
        const place = 'flag' + (flag > width - 60 ? ' at-end' : '');
        ruler.append(at(el('span', {class: place}, text), flag));
        lines.push(at(el('i', {class: 'wrong'}), flag));
    }
    return el('div', {class: 'grid', 'aria-hidden': 'true'}, el('div', {class: 'time'}, lines));
}

/* ---- Rows ---- */

const HIGH = two ? 36 : 24, MIDDLE = HIGH / 2;

/*
 * A program is a line for as long as it ran: thick while it was on its own, thin while one that
 * it has started was running. The first run grows up from the middle of the row, the second down.
 */
function bar(p, i) {
    const run = p.runs[i];
    if (isAway(run)) return null;
    const list = parts(p, i);
    const seen = list.filter(([from, to]) => to >= state.from && from <= state.to);
    const d = seen.map(([from, to, own]) => {
        const left = Math.max(-2, x(from)), high = own ? (two ? 8 : 10) : 2;
        const long = Math.max(list.length === 1 ? 2 : .6, Math.min(width + 2, x(to)) - left);
        const top = !two ? MIDDLE - high / 2 : i ? MIDDLE + .5 : MIDDLE - high - .5;
        return `M${left.toFixed(1)} ${top}h${long.toFixed(1)}v${high}h${(-long).toFixed(1)}z`;
    });
    const isCalm = two && !p.hot && !p.missing && !p.marks.length;
    const color = two ? sides[i] + (isCalm ? ' calm' : '') : 'c' + (colors.get(p.name) || 0);
    return svg('path', {d: d.join(''), class: 'bar ' + color});
}

/* Those at almost the same place share one mark. */
function marks(p, i) {
    const list = [], joined = [];
    for (const m of p.marks) {
        if (!isInside(m.at[i]) || (ranOnce(m.f) && m.f.program === p.i)) continue;
        list.push({f: m.f, bad: isWrong(wordsAt(m), i), x: x(m.at[i])});
    }
    for (const {f, bad, x: left} of list.sort((l, r) => l.x - r.x)) {
        const last = joined[joined.length - 1];
        const isFree = !last || left - last.x >= 8 + 9 * last.list.length;
        if (isFree) joined.push({list: [f], bad, x: left});
        else Object.assign(last, {list: [...last.list, f], bad: last.bad || bad});
    }
    return joined.map(m => {
        const all = m.list.map(f => f.no).join(' ');
        const text = m.list.length > 3 ? '\u00d7' + m.list.length : all;
        return at(el('button', {
            class: `mark ${sides[i]}${m.bad ? ' wrong' : ''}`,
            tabindex: -1, 'aria-label': 'Difference ' + text, 'data-numbers': all,
            onclick: e => { e.stopPropagation(); go(m.list[0], p); },
        }, text), m.x);
    });
}

/* What the row is in: a deep tree must not push the name out of sight. */
const guides = depth => Array.from({length: Math.min(depth, 10)}, (_, i, all) =>
    el('span', {class: 'guide' + (i === Math.min(depth, 10) - 1 ? ' bend' : '')}));

function tags(p) {
    const list = p.missing ? [el('span', {class: 'dim'}, letters[p.only] + ' only')] : [];
    const bad = p.runs.map((r, i) => r && r.bad ? i : -1).filter(i => i >= 0);
    if (!bad.length) return list;
    const same = bad.length === 2 && p.runs[0].result === p.runs[1].result;
    const text = !two || same ? term(p.runs[bad[0]].result)
        : bad.map(i => `${letters[i]} ${term(p.runs[i].result)}`).join(', ');
    return [...list, el('span', {class: p === culprit ? 'bad' : 'dim'}, text)];
}

function nameOf(p, depth, isFolded, why) {
    const many = p.kids.length > 0, rest = p.own ? '\u2026 ' + p.own : p.args;
    /* If there is no room, the middle is left out. */
    const tail = rest.length > 22 ? 15 : 0, middle = rest.length - tail;
    const reason = !why ? null : why.command ? 'in the command line' : why.entry &&
        [term(names[why.entry[2]] ?? names[why.entry[4]]), ' ',
         code(marked(shortPath(names[why.entry[0]], 24)))];
    return el('div', {class: 'name'}, guides(depth),
        el('button', {class: 'fold' + (many ? '' : ' leaf'), tabindex: -1,
                      'aria-label': 'Child processes',
                      'aria-expanded': isFolded ? 'false' : 'true',
                      onclick: e => { e.stopPropagation(); fold(p); }},
           svg('svg', {width: 9, height: 9, viewBox: '0 0 9 9'},
               svg('path', {d: 'M2 0l5.5 4.5L2 9z'}))),
        el('button', {class: 'title', 'data-key': 'program-' + p.i, title: cut(p.command, 600),
                      'aria-expanded': state.open.has(p.i) ? 'true' : 'false',
                      onclick: e => { e.stopPropagation(); toggle(p); }},
           el('b', null, marked(p.name)),
           rest ? el('span', {class: 'start'}, marked(rest.slice(0, middle))) : null,
           tail ? el('span', null, marked(rest.slice(middle))) : null),
        isFolded && many ? el('span', {class: 'dim more'}, `(${number(p.size - 1)})`) : null,
        reason ? el('span', {class: 'why'}, reason) : null, el('span', {class: 'tags'}, tags(p)));
}

/* How long it took in each run and what the difference is, or in one run how long on its own. */
function numbers(took_, own) {
    const text = (time, class_) =>
        el('span', {class: class_}, isThere(time) ? duration(time) : '\u2013');
    if (!two) {
        const much = own > runs[0].took * .1 ? 'much' : 'dim';
        return el('div', {class: 'numbers num'}, text(took_[0]),
                  isThere(own) ? text(own, much) : el('span'));
    }
    const [a, b] = took_;
    return el('div', {class: 'numbers num'}, text(a), text(b),
              el('span', {class: 'dim'}, isThere(a) && isThere(b) ? change(b - a) : ''));
}

function programRow(p, depth, isFolded, why) {
    const time = el('div', {class: 'time'},
        svg('svg', {width, height: HIGH, 'aria-hidden': 'true'}, runs.map((_, i) => bar(p, i))),
        two ? runs.map((_, i) => marks(p, i)) : null);
    return el('div', {class: 'row' + (state.open.has(p.i) ? ' open' : ''), 'data-program': p.i,
                      onclick: () => toggle(p)},
              nameOf(p, depth, isFolded, why), time,
              numbers(runs.map((_, i) => p.runs[i] ? took(p, i) : null),
                      two ? null : onItsOwn(p, 0)));
}

/* Thirty at once are drawn on as many lines as ran at the same time. */
function groupRow(g, depth) {
    const most = Math.max(...g.high), wide = most <= 6, gap = wide ? 2 : most < 40 ? 1 : 0;
    const high = wide ? 15 : Math.min(5, 240 / most);
    const tiles = [];
    let top = 4;
    runs.forEach((_, i) => {
        if (!g.high[i]) return;
        const color = two ? sides[i] : 'c' + (colors.get(g.name) || 0);
        for (const [k, lane] of g.lanes[i]) {
            const run = k.runs[i];
            if (isAway(run)) continue;
            const left = Math.max(-1, x(run.start)), y = top + lane * (high + gap);
            const long = Math.max(1.5, Math.min(width + 1, x(run.end)) - left - 1);
            const room = Math.floor((long - 8) / 6.7);
            tiles.push(svg('rect', {x: left, y, width: long, height: high,
                                    class: 'tile ' + color, 'data-unit': k.i, 'data-run': i}));
            if (wide && k.label && room >= 4) {
                tiles.push(svg('text', {x: left + 5, y: y + 11}, cut(k.label, room)));
            }
        }
        top += g.high[i] * (high + gap) + 5;
    });
    const about = [
        g.only >= 0 ? letters[g.only] + ' only' : null,
        g.kinds.length > 1 ? cut(g.kinds.join(', '), 80) : null,
        most > 1 ? `${number(most)} parallel` : null,
    ].filter(Boolean).join(', ');
    const open = () => takeApart(g);
    return el('div', {class: 'row group', onclick: open},
        el('div', {class: 'name'}, guides(depth), el('span', {class: 'fold leaf'}),
           el('button', {class: 'title', 'data-key': g.id, 'aria-expanded': 'false',
                         onclick: e => { e.stopPropagation(); open(); }},
              el('b', null, `${number(g.units.length)} \u00d7 ${g.name}`),
              el('small', null, about))),
        el('div', {class: 'time'},
           svg('svg', {width, height: Math.max(HIGH, top + 3), 'aria-hidden': 'true'}, tiles)),
        numbers(runs.map((_, i) => g.high[i] ? groupTook(g, i) : null), null));
}

function putTogether(g, depth) {
    const text = `Collapse ${number(g.units.length)} \u00d7 ${g.name}`;
    return el('div', {class: 'row pack'}, el('div', {class: 'name'}, guides(depth),
        el('button', {class: 'title link', 'data-key': g.id, onclick: () => takeApart(g)}, text)));
}

function takeApart(g) {
    if (state.apart.delete(g.id)) return draw();
    openGroup(g);
    draw();
}

function openGroup(g) {
    state.apart.add(g.id);
    for (const k of g.units) if (k.kids.length) state.folded.add(k.i);
}

const flip = (set, item) => { if (!set.delete(item)) set.add(item); };
function fold(p) { flip(state.folded, p.i); draw(); }
function toggle(p) { flip(state.open, p.i); draw(); }

/* What is shown, in this order: {p} or {group}, and how deep it is. */
function layout() {
    const list = [], why = new Map(), wanted = new Set();
    for (const p of state.query ? programs : []) {
        const reason = match(p, state.quiet);
        if (reason) why.set(p.i, reason);
        for (let k = p; reason && k && !wanted.has(k.i); k = k.parent) wanted.add(k.i);
    }
    const stack = programs.filter(p => !p.parent).reverse().map(p => ({p, depth: 0}));
    const push = (items, depth) => {
        for (const item of items.reverse()) stack.push({...item, depth});
    };
    while (stack.length) {
        const item = stack.pop(), {p, group, depth} = item;
        if (state.query) {
            if (!wanted.has(p.i)) continue;
            list.push({...item, why: why.get(p.i)});
            push(p.kids.map(k => ({p: k})), depth + 1);
        } else if (group) {
            const isApart = state.apart.has(group.id);
            list.push({...item, isApart});
            if (isApart) push(group.units.map(k => ({p: k})), depth);
        } else {
            const isFolded = state.folded.has(p.i);
            list.push({...item, isFolded});
            if (!isFolded) push([...p.entries], depth + 1);
        }
    }
    list.hits = why.size;
    return list;
}

/* ---- The events of one process ---- */

/* In the order of time, and how many of them are noise. */
function stepsOf(p) {
    const ref = p.only >= 0 ? p.only : here, both = two && p.only < 0;
    const quiet = {all: 0, different: 0};
    const list = [], left = new Set(p.marks), mine = [new Map(), new Map(), new Map(), new Map()];
    for (const m of p.marks) mine[kindOf(m.f)].set(m.f.name, m);
    lists(p).forEach((entries, kind) => entries.forEach(e => {
        const name = names[e[0]], m = mine[kind].get(name);
        const words = runs.map((_, i) => e[2 + 2 * i] < 0 ? null : names[e[2 + 2 * i]]);
        const times = runs.map((_, i) => words[i] === null ? null : e[3 + 2 * i]);
        if (!e[1] && !m) {
            quiet.all++;
            if (both && words[0] !== words[1]) quiet.different++;
            if (!state.quiet && !(found && found[e[0]])) return;
        }
        left.delete(m);
        /* The difference knows how it ended, the entry perhaps only how it began. */
        if (m && !m.f.what && m.f.program === p.i) {
            sides.slice(0, runs.length).forEach((side, i) => { words[i] = m.f[side] || words[i]; });
        }
        list.push({at: times, name, words, f: m && m.f, quiet: !e[1] && !m});
    }));
    for (const k of p.kids) {
        const m = [...left].find(one => one.f.program === k.i && one.p === p);
        left.delete(m);
        list.push({at: runs.map((_, i) => k.runs[i] ? k.runs[i].start : null), kid: k, f: m && m.f,
                   words: runs.map((_, i) => k.runs[i] ? 'started' : null)});
    }
    for (const {f, at: times} of left) {
        if (!ranOnce(f)) list.push({at: times, name: f.name, words: [f.a, f.b], f});
    }
    /* A variable that the command was started with has no time if nobody has asked for it. */
    const time = s => timeIn(ref, {p, at: s.at}) ?? end + 1;
    list.sort((l, r) => time(l) - time(r));
    list.push({at: runs.map((_, i) => p.runs[i] ? p.runs[i].end : null), isEnd: true, name: 'exit',
               words: runs.map((_, i) => p.runs[i] ? ending(p.runs[i]) : null),
               f: p === culprit ? finish : null});
    return {list, quiet};
}

/* The runs that a process was in. */
const runsOf = p => !two ? [0] : p.only < 0 ? [0, 1] : [p.only];

const unit = end < 100e6 ? 'ms' : 's';
const shortTime = us =>
    (us / (unit === 'ms' ? 1000 : 1e6)).toFixed(end < 1e6 || unit === 's' ? 1 : 0);

/* What the runs had: once if it is the same in both. */
function values(s, shown) {
    const {f, words} = s, isContent = f && f.what && !ranOnce(f);
    const text = i => {
        if (isContent && half(f, i)) return value(half(f, i));
        if (!words[i]) return '\u2013';
        return value(s.isEnd ? term(words[i]).replace(/^exit /, '') : term(words[i]));
    };
    if (shown.length > 1 && !f && words[0] === words[1]) {
        return el('span', {class: 'value both dim'}, text(0));
    }
    return shown.map(i => {
        const bad = s.isEnd ? isBad(words[i]) : isWrong(words, i);
        const ink = bad ? 'bad' : shown.length === 1 || !words[i] ? 'dim' : '';
        return el('span', {class: `value ${two ? sides[i] : ''} ${ink}`}, text(i));
    });
}

function step(p, s) {
    const shown = runsOf(p), {f} = s, no = f && f !== finish ? f.no : '';
    const isDifferent = shown.length > 1 && (f || s.words[0] !== s.words[1]);
    const note = f && !s.at.some(isThere) ? 'no read recorded' : no ? noteOn(f) : '';
    const name = s.isEnd ? 'exit' : !s.kid ? code(marked(s.name))
        : el('button', {class: 'code link', onclick: () => reveal(s.kid)}, cut(title(s.kid), 110));
    const classes = ['step', isDifferent && 'other', s.quiet && 'dim',
                     f && f === state.chosen && 'chosen'];
    return el('div', {class: classes.filter(Boolean).join(' '), 'data-no': f ? f.no : null},
        el('span', {class: 'num dim'}, no),
        shown.map(i => el('span', {class: 'num dim'}, isThere(s.at[i]) ? shortTime(s.at[i]) : '')),
        el('span', {class: 'event'}, name, note ? el('span', {class: 'dim'}, ' ' + note) : null),
        values(s, shown));
}

function facts(p) {
    const list = el('dl'), ran = [0, 1].filter(i => p.runs[i]);
    const add = (name, get, class_) => {
        const all = ran.map(get);
        if (!all.some(Boolean)) return;
        list.append(el('dt', null, name));
        if (all.every(v => v === all[0])) list.append(el('dd', {class: class_}, all[0]));
        else ran.forEach((i, n) => list.append(
            el('dd', {class: class_}, key(i), ' ', all[n] || '\u2013')));
    };
    add('Command', i => p.runs[i].command, 'code clamp');
    add('Executable', i => p.runs[i].path, 'code');
    add('Exec chain', i => (p.runs[i].via || []).join(', '), 'code');
    if (p.parent) {
        list.append(el('dt', null, 'Parent'), el('dd', null,
            el('button', {class: 'code link', onclick: () => reveal(p.parent)},
               cut(title(p.parent), 60))));
    }
    if (p.kids.length) {
        add('Self time', i => `${duration(onItsOwn(p, i))} of ${duration(took(p, i))}`, 'num');
    }
    return list;
}

function details(p, depth) {
    const {list, quiet} = stepsOf(p), side = el('div', {class: 'side'}, facts(p));
    const shown = runsOf(p), isPair = shown.length > 1;
    const check = el('input', {type: 'checkbox', 'data-key': 'quiet-' + p.i,
                               onchange: () => { state.quiet = !state.quiet; draw(); }});
    check.checked = state.quiet;
    side.style.setProperty('--depth', Math.min(depth, 6));
    const different = quiet.different ? `, ${number(quiet.different)} different` : '';
    const heads = el('div', {class: 'step heads'}, el('span'),
        shown.map(i => el('span', {class: 'num'}, two ? [key(i), ' '] : null, unit)),
        el('span', {class: 'event'}, 'Event',
           quiet.all ? el('label', null, check, `Noise (${number(quiet.all)}${different})`) : null),
        isPair ? shown.map(i => el('span', {class: 'value'}, key(i)))
               : el('span', {class: 'value'}, 'Result'));
    const box = el('div', {class: 'steps' + (isPair ? ' pair' : '')}, heads,
                   list.slice(0, state.steps).map(s => step(p, s)));
    if (list.length > state.steps) {
        box.append(el('button', {class: 'wide', onclick: () => { state.steps += 1000; draw(); }},
                      `Show more (${number(list.length - state.steps)} left)`));
    }
    if (p.dropped) box.append(el('p', {class: 'dim'}, `${number(p.dropped)} more ${OMITTED}`));
    return el('div', {class: 'more-of', 'data-details': p.i}, side, box);
}

/* ---- The whole timeline ---- */

const search = el('input', {type: 'search', title: 'Shortcut: /',
                            placeholder: 'Filter: process, file, variable, host',
                            'aria-label': 'Search'});
const hint = el('span', {class: 'dim hint', role: 'status'});
const back = el('button', {class: 'plain', hidden: true, onclick: () => { zoom(0, end); draw(); }},
                'Reset zoom');
const stepper = el('span', {class: 'stepper'});

function draw() {
    const active = document.activeElement;
    const focus = page.contains(active) ? active.dataset.key : null;
    const list = layout(), shown = [];
    width = Math.max(120, ruler.clientWidth);
    shown.push(drawRuler(ticks()));
    for (const {p, group, depth, isApart, isFolded, why} of list.slice(0, state.rows)) {
        if (group) shown.push(isApart ? putTogether(group, depth) : groupRow(group, depth));
        else shown.push(programRow(p, depth, isFolded, why));
        if (p && state.open.has(p.i)) shown.push(details(p, depth));
    }
    rows.replaceChildren(...shown);
    if (list.length > state.rows) rows.append(nextRows(list.length - state.rows));
    if (state.query) sayMatches(list.hits);
    hint.textContent = state.query ? count(list.hits, 'match', 'matches') : '';
    if (data.hidden) {
        const left = count(data.hidden, 'more process', 'more processes');
        rows.append(el('p', {class: 'empty'}, `${left} ${OMITTED}`));
    }
    back.hidden = state.from === 0 && state.to === end;
    drawStepper();
    const same = focus && page.querySelector(`[data-key="${focus}"]`);
    if (same) same.focus({preventScroll: true});
}

function nextRows(left) {
    return el('button', {class: 'wide next', onclick: () => {
        const at_ = state.rows;
        state.rows += MOST_ROWS;
        draw();
        rows.querySelectorAll('.title')[at_].focus({preventScroll: true});
    }}, `Show ${number(Math.min(MOST_ROWS, left))} more of ${number(left)}`);
}

/* What is not shown must be said. */
function sayMatches(hits) {
    const quiet = state.quiet ? 0 : programs.filter(p => match(p, true)).length - hits;
    if (quiet) {
        const text = count(quiet, 'more match', 'more matches') + ' in noise ';
        rows.append(el('p', {class: 'empty'}, text,
            el('button', {class: 'plain', onclick() {
                state.quiet = true;
                draw();
                search.focus();
            }}, 'Show noise')));
    } else if (!hits) {
        rows.append(el('p', {class: 'empty'}, 'No matches'));
    }
}

function drawStepper() {
    const now_ = stops.indexOf(state.chosen), n = stops.length;
    if (n < 2) return;
    const button = (name, text, to) => el('button', {class: 'plain', 'data-key': name,
                                                     'aria-label': text, title: text,
                                                     onclick: () => go(stops[(to + n) % n])},
                                          name === 'next' ? '\u203a' : '\u2039');
    stepper.replaceChildren(button('previous', 'Previous difference (p)', now_ < 0 ? -1 : now_ - 1),
        el('span', {class: 'num'},
           `${now_ < 0 ? '\u2013' : now_ + 1} / ${number(n)}`),
        button('next', 'Next difference (n)', now_ + 1));
}

/* Opens a program and all that lead to it, and goes there. */
function reveal(p, no) {
    if (state.query) {
        search.value = '';
        find('');
    }
    for (let k = p; k; k = k.parent) {
        if (k.group && !state.apart.has(k.group.id)) openGroup(k.group);
        if (k !== p) state.folded.delete(k.i);
    }
    state.open.add(p.i);
    if (p.runs.every(isAway)) zoom(0, end);
    state.rows = Math.max(state.rows, layout().findIndex(one => one.p === p) + 50);
    draw();
    const row = rows.querySelector(`[data-program="${p.i}"]`);
    const step = no && rows.querySelector(`[data-details="${p.i}"] [data-no="${no}"]`);
    row.querySelector('.title').focus({preventScroll: true});
    /* Both, if there is room for them. */
    const high = step ? step.getBoundingClientRect().bottom - row.getBoundingClientRect().top : 0;
    const isFar = high > innerHeight - 160;
    const calm = matchMedia('(prefers-reduced-motion: reduce)').matches;
    (isFar ? step : row).scrollIntoView({block: isFar ? 'center' : 'start',
                                         behavior: calm ? 'auto' : 'smooth'});
}

/* Goes to a difference: where it was found, or in this program. */
function go(f, p) {
    if (!f.place) return;
    if (f.place.at.some(t => isThere(t) && !isInside(t))) zoom(0, end);
    state.chosen = f;
    reveal(p || f.place.p, f.no);
    /* So that a link can lead to it. */
    if (f.no) history.replaceState(null, '', '#' + f.no);
}

function timeline() {
    const swatch = d =>
        svg('svg', {width: 20, height: 12, 'aria-hidden': 'true'}, svg('path', {d}));
    const heads = two ? [key(0), key(1), 'B \u2212 A'] : ['total', 'self'];
    const all = count(programs.length + (data.hidden || 0), 'process', 'processes');
    return el('section', {class: 'timeline' + (two ? ' two' : '')},
        el('div', {class: 'bar-top'},
           el('h2', null, 'Timeline ', el('span', {class: 'dim'}, all)),
           el('span', {class: 'finder'}, search, hint, back), stepper,
           el('span', {class: 'legend dim'}, el('span', null, swatch('M0 2h20v8h-20z'), 'self'),
              el('span', null, swatch('M0 5h20v2h-20z'), 'child running'))),
        el('div', {class: 'ruler'}, el('div', {class: 'name'}), ruler,
           el('div', {class: 'numbers'}, heads.map(h => el('span', null, h)))),
        rows);
}

/* ---- Mouse ---- */

/* Where the pointer is along the time, from 0 to 1, or null if it is beside it. */
function partAt(e) {
    const {left, right} = ruler.getBoundingClientRect(), part = (e.clientX - left) / (right - left);
    return part >= 0 && part <= 1 ? part : null;
}
const timeAt = part => state.from + part * (state.to - state.from);

/*
 * Dragging along the time shows this part of it. No click follows that could open something:
 * what was under the pointer is drawn anew before.
 */
function drags(area) {
    const shade = el('div', {class: 'shade', hidden: true});
    let start = null, isMoved = false;
    document.body.append(shade);
    area.addEventListener('pointerdown', e => {
        const part = partAt(e);
        isMoved = false;
        if (e.button || part === null || e.pointerType === 'touch') return;
        if (e.target.closest('.more-of, .mark')) return;
        start = {x: e.clientX, part};
    });
    const clamp = clientX => {
        const {left, right} = ruler.getBoundingClientRect();
        return Math.max(left, Math.min(right, clientX));
    };
    addEventListener('pointermove', e => {
        if (!start || (!isMoved && Math.abs(e.clientX - start.x) < 5)) return;
        const {top, bottom} = ruler.getBoundingClientRect(), to = clamp(e.clientX);
        isMoved = true;
        shade.hidden = false;
        tip.hidden = true;
        shade.style.left = Math.min(start.x, to) + 'px';
        shade.style.width = Math.abs(to - start.x) + 'px';
        shade.style.top = top + 'px';
        const last = Math.min(innerHeight, rows.getBoundingClientRect().bottom);
        shade.style.height = Math.max(bottom, last) - top + 'px';
    });
    const finishDrag = e => {
        if (start && isMoved && e.type === 'pointerup') {
            const {left, width: long} = ruler.getBoundingClientRect();
            const part = (clamp(e.clientX) - left) / long;
            const from = Math.min(part, start.part), to = Math.max(part, start.part);
            zoom(timeAt(from), timeAt(to));
            draw();
        }
        start = null;
        shade.hidden = true;
    };
    addEventListener('pointerup', finishDrag);
    addEventListener('pointercancel', finishDrag);
}

function showTip(e, ...content) {
    tip.replaceChildren(...content.filter(isThere));
    tip.hidden = false;
    const {offsetWidth: wide, offsetHeight: high} = tip;
    const top = e.clientY + high + 24 > innerHeight ? e.clientY - high - 12 : e.clientY + 16;
    tip.style.left = Math.max(8, Math.min(innerWidth - wide - 8, e.clientX + 14)) + 'px';
    tip.style.top = top + 'px';
}

/* What a program did at about this time. */
function around(p, i, time) {
    const within = (state.to - state.from) / width * 6, list = [];
    for (const e of lists(p).flat()) {
        const word = e[2 + 2 * i], away = Math.abs(e[3 + 2 * i] - time);
        if (word < 0 || away > within) continue;
        list.push({matters: e[1], away, word: names[word], name: names[e[0]]});
    }
    return list.sort((l, r) => r.matters - l.matters || l.away - r.away);
}

const both = f => [noteOn(f) ? noteOn(f) + ' ' : '', half(f, 0) || half(f, 1) ?
    [key(0), ` ${half(f, 0)}  `, key(1), ` ${half(f, 1)}`] : null];

function hover(e) {
    const part = partAt(e), row = e.target.closest('.row');
    const mark = e.target.closest('.mark'), tile = e.target.closest('.tile');
    now.hidden = tip.hidden = part === null || !e.target.closest('.time');
    if (now.hidden) return;
    now.style.left = part * 100 + '%';
    now.textContent = duration(timeAt(part));
    if (mark) {
        const list = mark.dataset.numbers.split(' ').slice(0, 6).map(no => ordered[no - 1]);
        showTip(e, ...list.map(f => el('div', {class: 'said'},
                                       el('b', null, f.no + ' '), code(cut(f.name, 80)),
                                       el('div', null, both(f)))));
    } else if (tile) {
        const unit_ = programs[tile.dataset.unit];
        showTip(e, el('div', {class: 'code'}, cut(title(mainOf(unit_)), 140)), timesOf(unit_));
    } else if (row && row.dataset.program) {
        tipOf(e, programs[row.dataset.program], row, timeAt(part));
    } else {
        tip.hidden = true;
    }
}

const timesOf = p => el('div', {class: 'dim num'}, runs.map((_, i) =>
    p.runs[i] ? [two ? key(i) : null, ` ${duration(took(p, i))}  `] : null));

function tipOf(e, p, row, time) {
    const isLower = e.clientY - row.getBoundingClientRect().top > MIDDLE;
    const i = !two ? 0 : p.only >= 0 ? p.only : isLower ? 1 : 0;
    const part = parts(p, i).find(([from, to]) => time >= from && time <= to);
    const list = around(p, i, time), more = list.length - 4;
    showTip(e, el('div', {class: 'code'}, cut(title(p), 140)), timesOf(p),
        part ? el('div', {class: 'dim'}, part[2] ? 'self' : 'child running') : null,
        !list.length ? null : el('ul', null,
            list.slice(0, 4).map(s => el('li', null, el('span', {class: 'dim'}, term(s.word) + ' '),
                                                     code(cut(s.name, 80)))),
            more > 0 ? el('li', {class: 'dim'}, `${more} more`) : null));
}

/* ---- Keyboard ---- */

function goBack() {
    if (state.query) {
        search.value = '';
        find('');
    } else if (state.from !== 0 || state.to !== end) {
        zoom(0, end);
    } else {
        state.open.clear();
        state.chosen = null;
    }
    draw();
}

document.addEventListener('keydown', e => {
    if (e.metaKey || e.ctrlKey || e.altKey) return;
    if (e.key === 'Escape') return goBack();
    if (e.target === search) return;
    if (e.key === '/') {
        e.preventDefault();
        search.focus();
        return search.select();
    }
    const button = {n: 'next', p: 'previous'}[e.key];
    const step = stepper.querySelector(`[data-key="${button}"]`);
    if (step) return step.click();
    const row = e.target.closest && e.target.closest('.row');
    if (!row) return;
    const p = programs[row.dataset.program], all = [...rows.querySelectorAll('.title')];
    const from = all.indexOf(row.querySelector('.title'));
    const to = all[{ArrowDown: from + 1, ArrowUp: from - 1, Home: 0, End: all.length - 1}[e.key]];
    if (to) {
        e.preventDefault();
        to.focus();
    }
    const arrow = p && state.folded.has(p.i) ? 'ArrowRight' : 'ArrowLeft';
    if (p && p.kids.length && e.key === arrow) fold(p);
});

let waiting = 0, resized = 0;
search.addEventListener('input', () => {
    clearTimeout(waiting);
    waiting = setTimeout(() => {
        find(search.value.trim().toLowerCase());
        state.rows = MOST_ROWS;
        draw();
    }, 120);
});
addEventListener('resize', () => { clearTimeout(resized); resized = setTimeout(draw, 80); });

/* ---- What could not be seen ---- */

function unseen() {
    const items = data.gaps.flatMap((lines, i) =>
        lines.map(line => el('li', null, two ? [key(i), ' '] : null, gap(line))));
    if (!items.length) return null;
    return el('section', {class: 'unseen', id: 'unseen'},
              el('h2', null, 'Not recorded'),
              el('ul', null, items));
}

const trace = timeline();
page.replaceChildren(...[head(), ...result(), trace, unseen()].filter(Boolean));
document.body.append(tip);
drags(trace);
trace.addEventListener('pointermove', hover);
trace.addEventListener('pointerleave', () => { tip.hidden = now.hidden = true; });
draw();
const linked = stops.find(f => String(f.no) === location.hash.slice(1));
if (linked) go(linked);
})();
