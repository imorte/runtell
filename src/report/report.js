'use strict';
/*
 * Draws the report. Everything in `data` comes from records and can be anything, so it only ever
 * becomes text: no innerHTML, no attributes that could run or load something.
 *
 * The page answers first: what was different, or where the time went. Then comes the timeline,
 * and in it, on demand, what each program did.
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
const key = i => el('span', {class: 'key ' + sides[i]}, letters[i]);
const strip = path => path.replace(/^\.\/(?=.)/, '');
const baseOf = path => path.replace(/^.*\/(?=[^/])/, '');
const listOf = items =>
    items.map((x, i) => [i === 0 ? '' : i === items.length - 1 ? ' and ' : ', ', x]);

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
const named = text => text.replace(/\bin ([AB])\b/g, (_, l) => 'in ' + called[letters.indexOf(l)])
                          .replace(' -> ', ', ');

/* What did not work. The words are those of the program. */
const BAD = new Set([
    'not found', 'not allowed', 'no access', 'failed', 'refused by', 'no answer from',
    'no way to', 'not set', 'no such host', 'no such socket', 'already in use', 'cannot listen',
    'lookup failed',
]);
const isBad = word =>
    Boolean(word) && (BAD.has(word) || /^(exit code (?!0$)|killed by )/.test(word));

/* The same words when nothing comes after them. */
const ALONE = new Map([
    ['connected to', 'connected'], ['refused by', 'refused'], ['no answer from', 'no answer'],
    ['no way to', 'out of reach'], ['sent to', 'sent'], ['listened on', 'listened'],
    ['wrote', 'written'], ['set by a program of the run itself', 'set during the run'],
    ['set from outside', 'set beforehand'],
]);
const alone = word => ALONE.get(word) || word;

/* Of a file, a host or a variable that did not work out. */
const FAILURES = new Map([
    ['not found', 'was not found'], ['not set', 'was not set'], ['no such host', 'was not found'],
    ['refused by', 'refused the connection'], ['no answer from', 'did not answer'],
    ['no way to', 'could not be reached'], ['not allowed', 'could not be used'],
    ['already in use', 'was already in use'], ['no access', 'could not be used'],
]);

/* One step of a program: words, with the name in the place of the star. */
const STEPS = new Map([
    ['written', 'wrote *'], ['not found', 'looked for *, which was not there'],
    ['there', 'checked *'], ['maybe changed', 'opened * for writing'],
    ['refused by', '* refused the connection'], ['no answer from', '* did not answer'],
    ['no way to', '* could not be reached'], ['no such host', 'looked up *, which does not exist'],
    ['not allowed', 'was not allowed to use *'], ['no access', 'had no access to *'],
    ['failed', '* failed'], ['written and deleted', 'wrote * and deleted it again'],
    ['set', 'asked for *, which was set'], ['not set', 'asked for *, which was not set'],
    ['already in use', '* was already in use'],
]);

function tell(word, name) {
    const text = STEPS.get(word), shown = code(marked(name));
    if (!text && word[0] === '"') return ['asked for ', shown, ', which was ', code(word)];
    if (!text) return [word + ' ', shown];
    const [before, after] = text.split('*');
    return [before, shown, after];
}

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

/* In a single run the programs that worked longest have a color, like the services in a trace. */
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

const PROGRAMS = 'What programs did';
const ranOnce = f => /^ran only/.test(f.what || '');
const isExit = f => f.section === PROGRAMS && /^(exit code|killed by)/.test(f.a || f.b || '');

/* Some sentences are better as a word and what each of the runs had. */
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
const ending = run => run ? run.result || 'its end was not seen' : 'did not run';
const finish = !two || !culprit ? null : {
    name: title(culprit), section: 'Programs', no: 'end', program: culprit.i,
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
const kindOf = f => ({'Network': 1, 'Environment variables': 2, [PROGRAMS]: 3})[f.section] || 0;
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

/* Otherwise one of each kind before there is a second one. */
const amounts = new Map(), varied = [];
for (const f of differences) {
    const n = amounts.get(f.section) || 0;
    amounts.set(f.section, n + 1);
    varied.push([n, f]);
}
varied.sort((x, y) => x[0] - y[0]);
const FEW = 4;
const first = (near.length ? [...near] : varied.map(v => v[1]))
    .slice(0, differences.length > FEW ? FEW - 1 : FEW);
const timeOf = f => f.place ? timeIn(here, f.place) || 0 : 0;
first.sort((x, y) => timeOf(x) - timeOf(y));
const ordered = [...new Set([...first, ...near, ...differences])];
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
    quiet: false,        /* also what hardly ever matters */
    all: false,          /* the table of differences */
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
const placeOf = r => [`${systems.get(r.os) || r.os} ${r.arch}`,
    r.started.replace('T', ' ').replace(/(:\d\d)?Z$/, ' UTC')].filter(Boolean).join(', ');

function head() {
    const commands = [...new Set(runs.map(r => r.command))].join('  /  ');
    const same = two && placeOf(runs[0]) === placeOf(runs[1]);
    const switcher = el('button', {
        class: 'quiet icon', title: 'Light or dark', 'aria-label': 'Light or dark',
        onclick: () => { root.dataset.theme = isDark() ? 'light' : 'dark'; },
    }, svg('svg', {width: 16, height: 16, viewBox: '0 0 16 16', 'aria-hidden': 'true'},
           svg('circle', {cx: 8, cy: 8, r: 6.2, class: 'ring'}),
           svg('path', {d: 'M8 1.8a6.2 6.2 0 0 1 0 12.4z', class: 'half'})));
    const copier = el('button', {class: 'quiet', onclick: () => copy(copier)}, 'Copy as text');
    const result = r => !r.result ? el('span', {class: 'bad'}, 'the record was cut short') :
        el('span', {class: r.bad ? 'bad' : 'good'}, (r.bad ? '\u2715 ' : '\u2713 ') + r.result);
    return el('header', {class: 'head'},
        el('div', null, el('span', {class: 'command code'}, commands),
           runs.map((r, i) => el('span', {class: 'run'},
               two ? key(i) : null, el('b', null, bare[i]),
               result(r), el('span', {class: 'num'}, duration(r.took)),
               same ? null : el('span', {class: 'dim'}, placeOf(r)))),
           same ? el('span', {class: 'dim place'}, 'both on ' + placeOf(runs[0])) : null),
        el('span', {class: 'tools'}, copier, switcher));
}

/* ---- The answer ---- */

/* A difference as a sentence. */
function says(f) {
    const name = code(strip(cut(f.name, 70))), words = wordsAt(placeAt(f));
    const mine = words[here], theirs = words[other];
    const me = called[here], them = called[other];
    if (/^other contents/.test(f.what || '')) return [name, ' has other contents'];
    if (ranOnce(f)) return [name, ' ', named(f.what)];
    if (f.what) return [name, ': ', named(f.what)];
    if (mine === theirs) return [name, ' has another value, which is hidden'];
    if (mine === 'not found' && !theirs) {
        return [name, ` was looked for only in ${me}, and not found`];
    }
    if (FAILURES.has(mine)) return [name, ` ${FAILURES.get(mine)} in ${me}`];
    if (!theirs || FAILURES.has(theirs)) {
        return [name, ` was ${alone(mine || theirs)} only in ${me}`];
    }
    if (!mine) return [name, ` was ${alone(theirs)} only in ${them}`];
    return [name, `: ${alone(theirs)} in ${them}, ${alone(mine)} in ${me}`];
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

/* The headline and what is below it. */
function answer() {
    if (!two) return culprit ? answerFailure() : answerTime();
    if (culprit) return answerCulprit();
    const results = runs.map(r => endedAs(r.result)), isSame = results[0] === results[1];
    const ended = isSame ? `Both ${results[0].replace(/^was/, 'were')}. `
                         : `${called[0]} ${results[0]}, ${called[1]} ${results[1]}. `;
    const total = differences.length + (data.more || 0);
    if (!total) return [['No differences that matter'], [ended, pace(), moved()]];
    if (total === 1) return [says(differences[0]), [ended, pace()]];
    if (total < FEW) {
        const shown = differences.map(f => code(cut(strip(f.name), 40)));
        return [[listOf(shown), ' differ'], [ended, pace()]];
    }
    const kinds = [...amounts].map(([kind, n]) => `${titleOf(kind)} ${n}`).join(', ');
    return [[`${number(total)} differences`], [kinds + '. ', ended, pace()]];
}

const endedAs = result => !result ? 'was not seen to end'
    : /^killed/.test(result) ? 'was ' + result : 'ended with ' + result;

function answerCulprit() {
    const name = p => code(cut(title(p), 60)), p = name(culprit), where = called[worse];
    const ended = i => culprit.runs[i] ? endedAs(culprit.runs[i].result) : 'did not run';
    const against = `; in ${called[other]} it ${ended(other)}.`;
    if (near.length) {
        const {place} = near[0], isOwn = place.p === culprit;
        const later = duration(culprit.runs[worse].end - timeIn(worse, place));
        return [says(near[0]), ['That is the first difference that matters in ', name(place.p),
                                `. ${later} later `, isOwn ? 'it' : p, ' ', ended(worse), against]];
    }
    const failure = [`In ${where} it ${ended(worse)}`, against, ' '];
    if (!differences.length) {
        return [[p, ` failed in ${where}, and nothing else that matters was different`],
                [failure, 'What it printed may say more: Runtell does not record that.']];
    }
    return [[p, culprit.only < 0 ? ` failed in ${where}` : ` ran only in ${where}, and failed`],
            [failure, 'Nothing that matters was different in it before that, only elsewhere.']];
}

function answerFailure() {
    const run = culprit.runs[0], missed = lists(culprit).flat()
        .filter(e => e[1] && isBad(names[e[2]]) && e[3] <= run.end).sort((x, y) => y[3] - x[3])[0];
    const hint = missed && ['The last thing that was missing or failed before that, ',
                            duration(run.end - missed[3]), ' earlier: ',
                            tell(names[missed[2]], names[missed[0]]), '. '];
    return [[code(cut(title(culprit), 60)), ' failed: ' + run.result], [hint, whereTimeWent()]];
}

const partOf = time => Math.min(100, Math.round(time / Math.max(1, runs[0].took) * 100));

function answerTime() {
    const longest = shares(0)[0];
    if (!longest) return [['Runtell saw nothing of it'], []];
    return [[longest.shown, ` took ${partOf(longest.time)} % of the time`], whereTimeWent()];
}

function whereTimeWent() {
    const [longest, ...rest] = shares(0);
    if (!longest) return [];
    const others = rest.slice(0, 3).filter(s => partOf(s.time) >= 2);
    const total = duration(runs[0].took);
    return [longest.shown, ` was on its own for ${duration(longest.time)} of the ${total}`,
            others.length ? ', ' : '',
            listOf(others.map(s => [s.shown, ' ' + duration(s.time)])), '.'];
}

function pace() {
    const [a, b] = runs.map(r => r.took), slow = b > a ? 1 : 0;
    const ratio = Math.max(a, b) / Math.max(1, Math.min(a, b));
    const more = ratio >= 2 ? ratio.toFixed(1) + ' times as long'
                            : duration(Math.abs(b - a)) + ' longer';
    return Math.abs(b - a) < 1000 ? '' : `${called[slow]} took ${more}. `;
}

/* Which programs made the runs faster or slower. */
function moved() {
    const before = new Map(shares(0).map(s => [s.name, s.time]));
    const list = shares(1).map(s => ({...s, time: s.time - (before.get(s.name) || 0)}))
        .filter(s => Math.abs(s.time) > Math.max(5000, runs[0].took * .03))
        .sort((x, y) => Math.abs(y.time) - Math.abs(x.time)).slice(0, 3);
    if (!list.length) return null;
    const each = s =>
        [s.shown, ` took ${duration(Math.abs(s.time))} ${s.time > 0 ? 'more' : 'less'}`];
    return ['In all, ', listOf(list.map(each)), '. Times change from run to run.'];
}

/* ---- What was different ---- */

const titleOf = section => section === PROGRAMS ? 'Programs' : section;
/* What one of the runs had, in a few words. */
function half(f, i, words = wordsAt(placeAt(f))) {
    if (ranOnce(f)) return f.what.includes('in ' + letters[i]) ? 'ran' : 'did not run';
    if (f.what && !f.word) return '';
    return words[i] ? alone(words[i]) : 'not used';
}

/*
 * The runs are one line as long as they do the same, and then one line for each. Where they part
 * is the first difference.
 */
function fork() {
    const list = finish ? [...first, finish] : first, more = ordered.length - first.length;
    const both = programs.filter(p => p.only < 0).length;
    const line = (d, side) => svg('path', {d, class: side});
    const box = el('div', {class: 'fork'},
        el('div', {class: 'trunk'}, el('span', null, 'The same in both'), el('i'),
           el('small', null, count(both, 'program'))),
        svg('svg', {class: 'switch', viewBox: '0 0 60 164', 'aria-hidden': 'true'},
            line('M0 78.5C34 78.5 26 38 60 38', 'a'), line('M0 85.5C34 85.5 26 126 60 126', 'b')),
        list.map((f, i) => station(f, list[i - 1])));
    if (more > 0) box.insertBefore(moreStation(more), finish ? box.lastChild : null);
    return box;
}

function station(f, previous) {
    const words = i => {
        const where = el('span', {class: previous ? 'where' : null}, ` in ${called[i]}`);
        return el('span', {class: 'says ' + sides[i]},
            el('b', {class: isWrong(wordsAt(placeAt(f)), i) ? 'bad' : null}, half(f, i)), where);
    };
    const track = i => {
        const run = f === finish && culprit.runs[i], bad = run && run.bad;
        const sign = f !== finish ? f.no : !run ? '\u2013' : bad ? '\u2715' : '\u2713';
        return el('span', {class: 'track ' + sides[i], 'aria-hidden': 'true'},
                  el('span', {class: 'dot' + (bad ? ' wrong' : '')}, sign));
    };
    const what = el('span', {class: 'what'},
        el('span', {class: 'code', title: f.name}, shortPath(f.name, 30)),
        el('small', null, noteOn(f, previous)));
    return el('button', {class: 'station', onclick: () => go(f)},
              words(0), track(0), what, track(1), words(1));
}

function noteOn(f, previous) {
    if (f.what && !ranOnce(f)) return f.word || named(f.what);
    if (!near.length) return titleOf(f.section);
    if (!previous) return 'first difference';
    return duration(Math.max(0, timeOf(f) - timeOf(previous))) + ' later';
}

function moreStation(more) {
    const words = () => state.all ? 'hide them' : 'show all', text = el('small', null, words());
    const button = el('button', {class: 'station rest', 'aria-expanded': 'false', onclick: () => {
        state.all = !state.all;
        text.textContent = words();
        button.setAttribute('aria-expanded', state.all ? 'true' : 'false');
        drawTable();
    }}, el('span', {class: 'says a'}), el('span', {class: 'track a'}),
        el('span', {class: 'what'}, el('span', null, `${number(more)} more`), text),
        el('span', {class: 'track b'}));
    return button;
}

/* All of them, by kind. */
const table = el('div', {class: 'table', hidden: true});

function drawTable() {
    const body = el('tbody'), kinds = new Map();
    table.hidden = !state.all;
    if (!state.all) return;
    for (const f of ordered) {
        if (!kinds.has(f.section)) kinds.set(f.section, []);
        kinds.get(f.section).push(f);
    }
    for (const [kind, list] of kinds) {
        body.append(el('tr', {class: 'kind'}, el('th', {colspan: 5}, titleOf(kind) + ' ',
                                                el('span', {class: 'dim'}, number(list.length)))),
                    ...list.map(differenceRow));
    }
    if (data.more) {
        const left = count(data.more, 'more is', 'more are') + ' not in this report.';
        body.append(el('tr', null, el('td', {colspan: 5, class: 'dim'}, left)));
    }
    table.replaceChildren(el('table', null, el('thead', null, el('tr', null,
        el('th'), el('th', null, 'All differences'), el('th', null, key(0)), el('th', null, key(1)),
        el('th', null, 'Program'))), body));
}

function differenceRow(f) {
    const p = programs[f.program], times = f.times ? ` \u00d7${f.times}` : '', words = [f.a, f.b];
    const cell = i => el('td', {class: isWrong(words, i) ? 'bad' : words[i] ? null : 'dim'},
                         f.word && !i ? f.word + ': ' : '', half(f, i, words));
    return el('tr', {class: p ? 'go' : null, onclick: () => go(f, p)},
        el('td', {class: 'num dim'}, f.no),
        el('td', null, p ? el('button', {class: 'code'}, f.name) : code(f.name),
           el('span', {class: 'dim'}, times)),
        f.what && !f.word ? el('td', {colspan: 2}, named(f.what)) : [cell(0), cell(1)],
        el('td', {class: 'code dim'}, p ? cut(title(p), 40) : ''));
}

/* ---- Where nothing was different: a single line, and what happened along it ---- */

const stop = (name, note, last) =>
    el('div', {class: 'stop' + (last ? ' last' : '')}, name, el('i'), note);

function sameLine() {
    const seen = (kind, words) => new Set(programs.flatMap(p => lists(p)[kind])
        .filter(e => e[1] && (!words || words.includes(names[e[2]]))).map(e => e[0])).size;
    const read = seen(0, ['read', 'loaded']), hosts = seen(1);
    const written = seen(0, ['written', 'maybe changed', 'written and deleted']);
    const facts = [
        count(programs.filter(p => p.only < 0).length, 'program'),
        read ? count(read, 'file') + ' read' : 'No files read',
        written ? count(written, 'file') + ' written' : 'No files written',
        hosts ? count(hosts, 'host') : 'No network',
    ];
    const [a, b] = runs.map(r => r.result || 'the record was cut short');
    return el('div', {class: 'flat'},
        facts.map(text => stop(el('b', null, text), el('small', null, 'the same in both'))),
        stop(el('b', null, a === b ? a : `${a}, ${b}`),
             el('small', null, a === b ? 'in both' : ''), true));
}

/* The same as the text of `runtell show`, without the programs. */
const whole = new Set();
const EACH = 4;

function actionLine() {
    const kinds = new Map(), [run] = runs;
    for (const s of data.summary) {
        if (!kinds.has(s.section)) kinds.set(s.section, []);
        kinds.get(s.section).push(s);
    }
    const box = el('div', {class: 'flat'}, [...kinds].map(([kind, list]) => {
        const all = whole.has(kind), items = list.slice(0, all ? list.length : EACH).map(action);
        if (list.length > EACH) {
            const text = all ? 'fewer' : `and ${number(list.length - EACH)} more`;
            items.push(el('li', null, el('button', {class: 'dim', 'data-kind': kind, onclick() {
                if (all) whole.delete(kind); else whole.add(kind);
                const next = actionLine(), buttons = [...next.querySelectorAll('[data-kind]')];
                box.replaceWith(next);
                buttons.find(b => b.dataset.kind === kind).focus({preventScroll: true});
            }}, text)));
        }
        return stop(el('b', null, kind), el('ul', null, items));
    }));
    const result = el('b', {class: run.bad ? 'bad' : null},
                      run.result || 'the record was cut short');
    const last = stop(result, el('small', null, 'after ' + duration(run.took)), true);
    if (run.bad) last.classList.add('wrong');
    box.append(last);
    return box;
}

function action(s) {
    const can = s.program >= 0;
    const place = can && {f: s, p: programs[s.program], at: s.at};
    return el('li', null,
        s.what ? el('span', {class: runs[0].bad && isBad(s.what) ? 'bad' : 'dim'}, s.what) : null,
        el(can ? 'button' : 'span', {class: can ? 'code' : null, title: s.name,
                                     onclick: can && (() => go({...s, place}))},
           shortPath(s.name, 30)));
}

function story() {
    const [headline, sub] = answer(), title_ = el('h1', null, headline);
    const left = data.left && `Left out, because it hardly ever matters: ${data.left}.`;
    const notes = [...data.notes.map(named), left].filter(Boolean).map(n => el('p', null, n));
    if (data.gaps.some(g => g.length)) {
        notes.push(el('p', null, el('a', {href: '#unseen'}, 'What Runtell could not see')));
    }
    document.title = cut(title_.textContent, 80) + ' - ' + cut(runs[0].command, 40);
    return el('section', {class: 'story'}, title_, el('p', {class: 'sub'}, sub),
        !two ? actionLine() : stops.length ? fork() : sameLine(), table,
        notes.length ? el('div', {class: 'note'}, notes) : null);
}

/* ---- As text ---- */

/* In Markdown a name could be anything, too, such as a link. So names are code. */
const asCode = text => '`' + text.replace(/`/g, "'") + '`';
const plainly = text => /^[\w ,-]*$/.test(text) ? text : asCode(text);
const markdown = node => [...node.childNodes].map(c => c.nodeType === 3 ? c.data
    : c.classList.contains('code') ? asCode(c.textContent) : markdown(c)).join('');

function asText() {
    const [headline, sub] = answer().map(content => markdown(el('span', null, content)).trim());
    const cell = text => plainly(text).replace(/\|/g, '\\|'), lines = [headline, '', sub, ''];
    const row = f => [asCode(f.name), ...f.what && !f.word ? [named(f.what), '']
                                                           : [half(f, 0), half(f, 1)]];
    if (stops.length) {
        lines.push(`| | ${cell(called[0])} | ${cell(called[1])} |`, '| --- | --- | --- |');
        for (const f of stops.slice(0, 20)) {
            const [name, a, b] = row(f);
            lines.push(`| ${name.replace(/\|/g, '\\|')} | ${cell(a)} | ${cell(b)} |`);
        }
        if (stops.length > 20) lines.push('', `and ${number(stops.length - 20)} more`);
        lines.push('');
    }
    const how = two ? 'compared' : 'recorded';
    lines.push(`${asCode(runs[0].command)}, ${how} with Runtell ${data.tool}`);
    return lines.join('\n');
}

async function copy(button) {
    const before = button.textContent;
    let done = false;
    try {
        await navigator.clipboard.writeText(asText());
        done = true;
    } catch { /* The browser does not allow it. */ }
    button.textContent = done ? 'Copied' : 'Could not copy';
    setTimeout(() => { button.textContent = before; }, 1500);
}

/* ---- Time ---- */

const ruler = el('div', {class: 'time'}), rows = el('div', {class: 'rows'});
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
        const text = (two ? called[worse] + ' ' : '') + 'failed';
        const place = 'flag' + (flag > width - 60 ? ' at-end' : '');
        ruler.append(at(el('span', {class: place}, text), flag));
        lines.push(at(el('i', {class: 'wrong'}), flag));
    }
    return el('div', {class: 'grid', 'aria-hidden': 'true'}, el('div', {class: 'time'}, lines));
}

/* ---- Rows ---- */

const HIGH = two ? 44 : 30, MIDDLE = HIGH / 2;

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
        const left = Math.max(-2, x(from)), high = own ? 10 : 2.5;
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
        const isFree = !last || left - last.x >= 11 + 9 * last.list.length;
        if (isFree) joined.push({list: [f], bad, x: left});
        else Object.assign(last, {list: [...last.list, f], bad: last.bad || bad});
    }
    return joined.map(m => {
        const all = m.list.map(f => f.no).join(' ');
        const text = m.list.length > 3 ? m.list.length + ' differences' : all;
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
    const list = [], short = r => r.result.replace(/^(exit) code|^killed by /, '$1');
    if (p.missing) list.push(el('span', {class: 'tag'}, 'only in ' + called[p.only]));
    if (p === culprit) {
        const where = two ? ' in ' + called[worse] : '';
        const text = `\u2715 ${short(p.runs[worse])}${where}`;
        return [...list, el('span', {class: 'tag wrong'}, text)];
    }
    const bad = p.runs.map((r, i) => r && r.bad ? i : -1).filter(i => i >= 0);
    if (!bad.length) return list;
    const same = !two || (bad.length === 2 && p.runs[0].result === p.runs[1].result);
    const text = isAbove(p) ? 'passed on ' + short(p.runs[worse])
        : bad.map(i => short(p.runs[i]) + (same ? '' : ' in ' + called[i]))
             .slice(0, same ? 1 : 2).join(', ');
    return [...list, el('span', {class: 'dim'}, text)];
}

function nameOf(p, depth, isFolded, why) {
    const many = p.kids.length > 0, rest = p.own ? '\u2026 ' + p.own : p.args;
    /* If there is no room, the middle is left out. */
    const tail = rest.length > 22 ? 15 : 0, middle = rest.length - tail;
    const reason = !why ? null : why.command ? 'in its command'
        : why.entry && tell(names[why.entry[2]] ?? names[why.entry[4]],
                            shortPath(names[why.entry[0]], 24));
    return el('div', {class: 'name'}, guides(depth),
        el('button', {class: 'fold' + (many ? '' : ' leaf'), tabindex: -1,
                      'aria-label': 'Programs it started',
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
        isFolded && many ? el('span', {class: 'dim more'}, '+' + number(p.size - 1)) : null,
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
    const [a, b] = took_, more = b - a;
    const change = Math.abs(more) < 1000 ? 'same'
        : (more > 0 ? '+' : '\u2212') + duration(Math.abs(more));
    return el('div', {class: 'numbers num'}, text(a), text(b),
              el('span', {class: 'dim'}, isThere(a) && isThere(b) ? change : ''));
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
    const high = wide ? 17 : Math.min(6, 240 / most);
    const tiles = [];
    let top = 5;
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
                                    rx: wide && long > 8 ? 2.5 : 0,
                                    class: 'tile ' + color, 'data-unit': k.i, 'data-run': i}));
            if (wide && k.label && room >= 4) {
                tiles.push(svg('text', {x: left + 5, y: y + 12.5}, cut(k.label, room)));
            }
        }
        top += g.high[i] * (high + gap) + 5;
    });
    const about = [
        g.only >= 0 ? 'only in ' + called[g.only] : two ? 'the same in both' : null,
        g.kinds.length > 1 ? 'each ' + cut(g.kinds.join(', '), 80) : null,
        most > 1 ? `up to ${number(most)} at once` : 'one after the other',
    ].filter(Boolean).join('; ');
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
    const text = `Put the ${number(g.units.length)} \u00d7 ${g.name} together again`;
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

/* ---- What one program did ---- */

/* All its steps, in the order of time, and how many of them hardly ever matter. */
function stepsOf(p) {
    const ref = p.only >= 0 ? p.only : here, both = two && p.only < 0;
    const quiet = {all: 0, different: 0};
    const list = [], left = new Set(p.marks), mine = [new Map(), new Map(), new Map(), new Map()];
    for (const m of p.marks) mine[kindOf(m.f)].set(m.f.name, m);
    lists(p).forEach((entries, kind) => entries.forEach(e => {
        const name = names[e[0]], m = mine[kind].get(name);
        const words = runs.map((_, i) => e[2 + 2 * i] < 0 ? null : names[e[2 + 2 * i]]);
        const times = runs.map((_, i) => words[i] === null ? null : e[3 + 2 * i]);
        const differs = both && words[0] !== words[1];
        if (!e[1] && !m) {
            quiet.all++;
            if (differs) quiet.different++;
            if (!state.quiet && !(found && found[e[0]])) return;
        }
        left.delete(m);
        /* The difference knows how it ended, the entry perhaps only how it began. */
        if (m && !m.f.what && m.f.program === p.i) {
            sides.slice(0, runs.length).forEach((side, i) => { words[i] = m.f[side] || words[i]; });
        }
        list.push({at: times, name, words, f: m && m.f, differs: Boolean(m) || differs,
                   quiet: !e[1] && !m});
    }));
    for (const k of p.kids) {
        const m = [...left].find(one => one.f.program === k.i && one.p === p);
        left.delete(m);
        list.push({at: runs.map((_, i) => k.runs[i] ? k.runs[i].start : null), kid: k, f: m && m.f,
                   differs: both && k.only >= 0 && (Boolean(m) || Boolean(k.missing))});
    }
    for (const {f, at: times} of left) {
        if (!ranOnce(f)) list.push({at: times, name: f.name, words: [f.a, f.b], f, differs: true});
    }
    /* A variable that the command was started with has no time if nobody has asked for it. */
    const time = s => timeIn(ref, {p, at: s.at}) ?? end + 1;
    list.sort((l, r) => time(l) - time(r));
    const ends = runs.map((_, i) => p.runs[i] ? ending(p.runs[i]) : null);
    list.push({at: runs.map((_, i) => p.runs[i] ? p.runs[i].end : null), ends,
               f: p === culprit ? finish : null,
               differs: both && ends[0] !== ends[1]});
    return {list, quiet};
}

function stepText(s) {
    const {f, words, ends} = s;
    if (ends && s.differs) {
        return ['ended: ', runs.map((_, i) => [i ? ', ' : '',
            el('b', {class: worse === i ? 'bad' : null}, ends[i]), ` in ${called[i]}`])];
    }
    if (ends) {
        const text = ends.find(Boolean);
        return ['ended: ', el('span', {class: isBad(text) ? 'bad' : null}, text)];
    }
    const onlyIn = i => el('span', {class: 'dim'}, `only in ${called[i]}: `);
    if (s.kid) {
        return [s.differs ? onlyIn(s.kid.only) : null, 'started ',
                el('button', {class: 'code link', onclick: () => reveal(s.kid)},
                   cut(title(s.kid), 110))];
    }
    if (!s.differs) return tell(words.find(Boolean), s.name);
    const name = el('b', {class: 'code'}, marked(s.name));
    if (f && f.what && !f.word) return [name, ': ', named(f.what)];
    if (f && f.what) {
        const each = i => [i ? ', ' : '', f[sides[i]], ` in ${called[i]}`];
        return [name, `: ${f.word}, `, each(0), each(1)];
    }
    if (!words[0] || !words[1]) {
        return [onlyIn(words[0] ? 0 : 1), tell(words.find(Boolean), s.name)];
    }
    return [name, ' ', words.map((w, i) => [i ? ', ' : '',
        el('span', {class: isWrong(words, i) ? 'bad' : null}, alone(w)), ` in ${called[i]}`]),
        s.at.some(isThere) ? null
            : el('span', {class: 'dim'}, ', but nothing was seen to ask for it')];
}

/*
 * The line beside the steps is that of the fork above: one while both runs do the same, and two
 * from the first difference on.
 */
function rail(p, s, isParting, isApart) {
    const dot = (i, place) => {
        const bad = s.ends ? isBad(s.ends[i]) : s.f && isWrong(s.words || [], i);
        const sign = s.ends ? (bad ? '\u2715' : '\u2713') : s.f ? s.f.no : '';
        return el('i', {class: `dot ${place}${sign ? ' big' : ''}${bad ? ' wrong' : ''}`}, sign);
    };
    const line = (class_) => el('i', {class: 'rail ' + class_});
    const has = [0, 1].filter(i => isThere(s.at[i])), there = has.length ? has : [0, 1];
    const late = isParting ? ' late' : '';
    if (!isApart) {
        return el('span', {class: 'line', 'aria-hidden': 'true'},
                  line('one ' + (p.only >= 0 ? sides[p.only] : '')), dot(there[0] ?? 0, 'one'));
    }
    return el('span', {class: 'line', 'aria-hidden': 'true'},
        isParting ? svg('svg', {width: 44, height: 20, viewBox: '0 0 44 20'},
                        svg('path', {class: 'a', d: 'M21 0C21 12 13 8 13 20'}),
                        svg('path', {class: 'b', d: 'M23 0C23 12 31 8 31 20'})) : null,
        line('a' + late), line('b' + late), there.map(i => dot(i, sides[i])));
}

const unit = end < 100e6 ? 'ms' : 's';
const shortTime = us =>
    (us / (unit === 'ms' ? 1000 : 1e6)).toFixed(end < 1e6 || unit === 's' ? 1 : 0);

function steps(p, list) {
    const box = el('div', {class: 'steps'}), both = two && p.only < 0;
    let isApart = false;
    for (const s of list.slice(0, state.steps)) {
        const isParting = both && s.differs && !isApart, class_ = ['step'];
        isApart = isApart || isParting;
        if (isParting) class_.push('parting');
        if (s.quiet) class_.push('dim');
        if (s.f && s.f !== finish) class_.push('told');
        if (s.f && s.f === state.chosen) class_.push('chosen');
        box.append(el('div', {class: class_.join(' '), 'data-no': s.f ? s.f.no : null},
            runs.map((_, i) => el('span', {class: 'at num ' + (two ? sides[i] : '')},
                                  isThere(s.at[i]) ? shortTime(s.at[i]) : '')),
            rail(p, s, isParting, isApart), el('span', {class: 'text'}, stepText(s))));
    }
    if (list.length > state.steps) {
        box.append(el('button', {class: 'wide', onclick: () => { state.steps += 1000; draw(); }},
                      `Show more of the other ${number(list.length - state.steps)}`));
    }
    return box;
}

function facts(p) {
    const list = el('dl'), ran = [0, 1].filter(i => p.runs[i]);
    const add = (name, get, class_) => {
        const values = ran.map(get);
        if (!values.some(Boolean)) return;
        list.append(el('dt', null, name));
        if (values.every(v => v === values[0])) list.append(el('dd', {class: class_}, values[0]));
        else ran.forEach((i, n) => list.append(
            el('dd', {class: class_}, key(i), ' ', values[n] || 'none')));
    };
    add('Command', i => p.runs[i].command, 'code clamp');
    add('Program', i => p.runs[i].path, 'code');
    add('Started by way of', i => (p.runs[i].via || []).join(', '), 'code');
    if (p.parent) {
        list.append(el('dt', null, 'Started by'), el('dd', null,
            el('button', {class: 'code link', onclick: () => reveal(p.parent)},
               cut(title(p.parent), 60))));
    }
    if (p.kids.length) {
        add('On its own', i => `${duration(onItsOwn(p, i))} of ${duration(took(p, i))}`, 'num');
    }
    return list;
}

function details(p, depth) {
    const {list, quiet} = stepsOf(p), side = el('div', {class: 'side'}, facts(p));
    const check = el('input', {type: 'checkbox', 'data-key': 'quiet-' + p.i,
                               onchange: () => { state.quiet = !state.quiet; draw(); }});
    check.checked = state.quiet;
    side.style.setProperty('--depth', Math.min(depth, 6));
    const matters = quiet.all === 1 ? 'matters' : 'matter';
    const rest = ` Also ${number(quiet.all)} that hardly ever ${matters}` +
                 (quiet.different ? `, ${number(quiet.different)} of them different` : '');
    const left = p.dropped && `${number(p.dropped)} more are not in this report, ` +
                              'because it would be too large.';
    return el('div', {class: 'more-of', 'data-details': p.i}, side, el('div', {class: 'did'},
        el('div', {class: 'caption'},
           runs.map((_, i) => el('span', {class: 'at ' + (two ? sides[i] : '')},
                                 p.runs[i] ? [two ? key(i) : null, ' ' + unit] : null)),
           el('span', {class: 'line'}), el('strong', null, 'What it did, in this order'),
           quiet.all ? el('label', null, check, rest) : null),
        steps(p, list), left ? el('p', {class: 'dim'}, left) : null));
}

/* ---- The whole timeline ---- */

const search = el('input', {type: 'search', placeholder: 'Find a program, file, variable or host',
                            'aria-label': 'Search'});
const hint = el('span', {class: 'dim hint', role: 'status'});
const back = el('button', {class: 'plain', hidden: true, onclick: () => { zoom(0, end); draw(); }},
                'Show the whole run');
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
    hint.textContent = !state.query ? '' : !list.hits ? 'Nothing has it'
        : count(list.hits, 'program has', 'programs have') + ' it';
    if (data.hidden) {
        const left = count(data.hidden, 'more program is', 'more programs are');
        rows.append(el('p', {class: 'empty'},
                       left + ' not in this report, because it would be too large.'));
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
        const text = count(quiet, 'more program has it', 'more programs have it');
        rows.append(el('p', {class: 'empty'}, text + ', but only in what hardly ever matters. ',
            el('button', {class: 'plain', onclick() {
                state.quiet = true;
                draw();
                search.focus();
            }}, 'Show that, too')));
    } else if (!hits) {
        rows.append(el('p', {class: 'empty'},
                       'No program, file, variable or host has this in its name.'));
    }
}

function drawStepper() {
    const now_ = stops.indexOf(state.chosen), n = stops.length;
    if (n < 2) return;
    const button = (name, text, to) => el('button', {class: 'plain', 'data-key': name,
                                                     'aria-label': text,
                                                     onclick: () => go(stops[(to + n) % n])},
                                          name === 'next' ? '\u203a' : '\u2039');
    stepper.replaceChildren(button('previous', 'The difference before', now_ < 0 ? -1 : now_ - 1),
        el('span', {class: 'num'},
           now_ < 0 ? count(n, 'difference') : `${now_ + 1} of ${number(n)}`),
        button('next', 'The next difference', now_ + 1));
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

const KEYS = [
    ['/', 'find'], ['\u2191 \u2193', 'move'], ['\u2190 \u2192', 'fold'], ['Enter', 'open'],
    ...(stops.length > 1 ? [['n p', 'next and previous difference']] : []), ['Esc', 'back'],
];

function timeline() {
    const swatch = d =>
        svg('svg', {width: 34, height: 12, 'aria-hidden': 'true'}, svg('path', {d}));
    const heads = two ? [key(0), key(1), 'B \u2212 A'] : ['took', 'on its own'];
    const all = count(programs.length + (data.hidden || 0), 'program');
    return el('section', {class: 'timeline' + (two ? ' two' : '')},
        el('div', {class: 'bar-top'},
           el('h2', null, 'Timeline ', el('span', {class: 'dim'}, all)),
           el('span', {class: 'finder'}, search, hint, back), stepper,
           el('span', {class: 'legend'}, el('span', null, swatch('M0 1h34v10h-34z'), 'on its own'),
              el('span', null, swatch('M0 5h34v2.5h-34z'), 'a program it started was running'))),
        el('div', {class: 'ruler'}, el('div', {class: 'name'}), ruler,
           el('div', {class: 'numbers'}, heads.map(h => el('span', null, h)))),
        rows,
        el('p', {class: 'keys dim'}, 'Drag along the time to look closer. ',
           KEYS.map(([k, what]) => el('span', null, el('kbd', null, k), ' ' + what))));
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

const sentence = f => f.what ? named(f.what)
    : `${half(f, 0)} in ${called[0]}, ${half(f, 1)} in ${called[1]}`;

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
                                       el('div', null, sentence(f)))));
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
        part ? el('div', null, part[2] ? 'on its own' : 'a program it started was running') : null,
        !list.length ? null : el('ul', null,
            list.slice(0, 4).map(s => el('li', null, tell(s.word, cut(s.name, 80)))),
            more > 0 ? el('li', {class: 'dim'}, `and ${more} more`) : null));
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
        lines.map(line => el('li', null, two ? [key(i), ' '] : null, line)));
    if (!items.length) return null;
    return el('section', {class: 'unseen', id: 'unseen'},
              el('h2', null, 'What Runtell could not see'),
              el('ul', null, items));
}

const trace = timeline();
page.replaceChildren(...[head(), story(), trace, unseen()].filter(Boolean));
document.body.append(tip);
drags(trace);
trace.addEventListener('pointermove', hover);
trace.addEventListener('pointerleave', () => { tip.hidden = now.hidden = true; });
draw();
const linked = stops.find(f => String(f.no) === location.hash.slice(1));
if (linked) go(linked);
})();
