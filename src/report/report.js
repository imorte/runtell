'use strict';
/*
 * Draws the report. Everything in `data` comes from records and can be anything, so it only ever
 * becomes text: no innerHTML, no attributes that could run or load something.
 */
(() => {
const data = JSON.parse(document.getElementById('data').textContent);
const page = document.getElementById('page');
const programs = data.programs, runs = data.runs, names = data.names, two = runs.length === 2;
const sides = ['a', 'b'], letters = ['A', 'B'];
/* What the timeline marks: differences, or in a single run where it went in the network. */
const notable = two ? data.findings : data.summary.filter(s => s.section === 'Network' && s.program >= 0);

/* What failed. The words are those of the program. */
const BAD = new Set(['not found', 'not allowed', 'no access', 'failed', 'refused by', 'no answer from', 'no way to',
                     'no such host', 'no such socket', 'already in use', 'cannot listen', 'lookup failed']);
const isBadWord = word => Boolean(word) && (BAD.has(word) || /^(exit code (?!0$)|killed by )/.test(word));

/* ---- Small helpers ---- */

function el(tag, attributes, ...children) {
    const node = document.createElement(tag);
    for (const [key, value] of Object.entries(attributes || {})) {
        if (value === undefined || value === null || value === false) continue;
        if (key === 'class') node.className = value;
        else if (key.startsWith('on')) node.addEventListener(key.slice(2), value);
        else node.setAttribute(key, value === true ? '' : value);
    }
    for (const child of children.flat()) {
        if (child !== null && child !== undefined && child !== false) node.append(child);
    }
    return node;
}

function svg(tag, attributes, ...children) {
    const node = document.createElementNS('http://www.w3.org/2000/svg', tag);
    for (const [key, value] of Object.entries(attributes || {})) node.setAttribute(key, value);
    node.append(...children);
    return node;
}

function duration(us) {
    if (us < 1000) return us <= 0 ? '0 ms' : (us / 1000).toFixed(1) + ' ms';
    if (us < 999500) return Math.round(us / 1000) + ' ms';
    if (us < 59.95e6) return (us / 1e6).toFixed(us < 9.95e6 ? 2 : 1) + ' s';
    const seconds = Math.round(us / 1e6), minutes = Math.floor(seconds / 60);
    return minutes < 60 ? `${minutes} min ${seconds % 60} s` : `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

const count = (n, one, many) => n.toLocaleString('en') + ' ' + (n === 1 ? one : many || one + 's');
const key = i => el('span', {class: 'key ' + sides[i]}, letters[i]);
const ending = run => run.result || 'its end was not seen';

/* The found parts of a search are marked. */
function marked(text) {
    const at = state.query ? text.toLowerCase().indexOf(state.query) : -1;
    if (at < 0) return [text];
    const end = at + state.query.length;
    return [text.slice(0, at), el('mark', null, text.slice(at, end)), text.slice(end)];
}

/* ---- State ---- */

const MOST_ROWS = 400; /* at once */
const end = Math.max(1, data.end);
const state = {
    from: 0, to: end,       /* what part of the time is shown */
    query: '', only: false, /* only programs with differences */
    noise: false, all: false, whole: new Set(), rows: MOST_ROWS,
    folded: new Set(), open: new Map(), /* program -> tab */
};
const children = programs.map(() => []);
programs.forEach((p, i) => { p.depth = p.up < 0 ? 0 : programs[p.up].depth + 1; if (p.up >= 0) children[p.up].push(i); });

/*
 * An entry is [name, does it matter, what A saw, when, what B saw, when]. Names and what they saw
 * are numbers in the list of names, or -1.
 */
const seen = (e, i) => e[2 + 2 * i] === undefined || e[2 + 2 * i] < 0 ? null : {word: names[e[2 + 2 * i]], time: e[3 + 2 * i]};
const differs = e => two && e[2] !== e[4];
programs.forEach(p => { p.marks = []; });
notable.forEach(f => { if (f.program >= 0) programs[f.program].marks.push(f); });
programs.forEach(p => { p.different = two && (p.marks.length > 0 || p.missing === true); });

/* Which names have what was searched for. */
let found = null, lower = null;
function find(query) {
    state.query = query;
    if (!lower) lower = names.map(n => n.toLowerCase());
    found = query ? lower.map(n => n.includes(query)) : null;
}

/*
 * In a single run each program has its color, like a service in a trace. Those that come later
 * than the seventh share the gray one.
 */
const colors = new Map();
if (!two) programs.forEach(p => { if (!colors.has(p.name)) colors.set(p.name, colors.size < 7 ? colors.size + 1 : 0); });
const color = (p, i) => two ? `var(--${sides[i]})` : `var(--c${colors.get(p.name)})`;

/* ---- Head ---- */

const isDark = () => document.documentElement.dataset.theme ? document.documentElement.dataset.theme === 'dark'
                                                            : matchMedia('(prefers-color-scheme: dark)').matches;

const switcher = el('button', {class: 'plain', onclick: () => {
    document.documentElement.dataset.theme = isDark() ? 'light' : 'dark';
    nameTheme();
}});
const nameTheme = () => { switcher.textContent = isDark() ? 'Light theme' : 'Dark theme'; };
matchMedia('(prefers-color-scheme: dark)').addEventListener('change', nameTheme);
nameTheme();

function head() {
    const same = !two || runs[0].command === runs[1].command;
    const title = same ? runs[0].command : runs[0].command + '  /  ' + runs[1].command;
    document.title = title.slice(0, 80) + ' - Runtell';
    const systems = new Map([['macos', 'macOS'], ['linux', 'Linux'], ['windows', 'Windows']]);
    return [
        el('header', {class: 'head'}, el('h1', null, title),
           el('div', {class: 'tools'}, switcher)),
        el('div', {class: 'runs'}, runs.map((r, i) => el('div', null,
            el('span', null, two ? [key(i), ' '] : null, el('strong', null, r.name)),
            el('span', {class: r.bad || !r.result ? 'bad' : 'good'},
               (r.bad || !r.result ? '\u2715 ' : '\u2713 ') + (r.result || 'the record was cut short')),
            el('span', {class: 'num wide'}, duration(r.took)),
            el('span', {class: 'dim wide'}, (systems.get(r.os) || r.os) + ' ' + r.arch),
            el('span', {class: 'dim wide'}, r.started.replace('T', ' ').replace(/(:\d\d)?Z$/, ' UTC'))))),
    ];
}

/* ---- What was different ---- */

/* Puts a new section in the place of an old one, and the focus where it was. */
function replace(old, section, selector) {
    old.replaceWith(section);
    section.querySelector(selector).focus({preventScroll: true});
}

/* What both runs saw, or null if it can only be said in one sentence. */
const halves = f => f.what ? null : [f.a || null, f.b || null];
const nameOf = f => f.name + (f.times ? `  (\u00d7${f.times})` : '');

const FIRST = 5;

function differences() {
    if (!two) return null;
    const body = el('tbody'), box = el('div', {class: 'found'});
    const list = data.findings;
    const section = el('section', null, el('h2', null, 'What was different'), box);
    if (!list.length) {
        box.append(el('div', {class: 'none'}, runs[0].result === runs[1].result ? 'No differences that matter.'
                                                                                : 'No differences but how they ended.'));
    } else {
        box.append(el('table', null, el('thead', null, el('tr', null, el('th'), el('th'),
            el('th', null, key(0)), el('th', null, key(1)), el('th', null, 'Program'))), body));
    }
    list.slice(0, state.all ? list.length : FIRST).forEach((f, i) => {
        const parts = halves(f), p = programs[f.program];
        const value = text => el('td', {class: isBadWord(text) ? 'bad' : null},
                                 text === null ? el('span', {class: 'dim'}, 'no') : text);
        const go = () => p && show(f);
        const same = i > 0 && list[i - 1].section === f.section;
        body.append(el('tr', {class: (p ? 'go' : '') + (same ? ' same-kind' : ''), onclick: go,
                              onpointerenter: () => point(i), onpointerleave: () => point(-1)},
            el('td', null, same ? '' : f.section),
            el('td', null, p ? el('button', {class: 'code', onclick: e => { e.stopPropagation(); go(); }}, nameOf(f))
                 : el('span', {class: 'code'}, nameOf(f))),
            parts ? parts.map(value) : el('td', {colspan: 2}, f.what),
            el('td', {class: 'code dim'}, p ? p.name : '')));
    });
    if (list.length > FIRST) {
        const button = el('button', {class: 'more', onclick: () => { state.all = !state.all; replace(section, differences(), '.more'); }},
                          state.all ? 'Show only the first ' + FIRST : 'Show all ' + list.length);
        box.append(button);
    }
    if (data.more) box.append(el('div', {class: 'none dim'}, count(data.more, 'more is', 'more are') + ' not in this report.'));
    return section;
}

/* A single run: the same as the text of `runtell show`, without the programs. */
const EACH = 5;

function did() {
    if (two || !data.summary.length) return null;
    const groups = new Map();
    for (const s of data.summary) groups.set(s.section, [...groups.get(s.section) || [], s]);
    const groupOf = new Map([...groups.keys()].map((title, i) => [title, i]));
    const box = el('div', {class: 'did'}), section = el('section', null, el('h2', null, 'What it did'), box);
    for (const [title, list] of groups) {
        const button = `[data-group="${groupOf.get(title)}"]`;
        const all = state.whole.has(title), items = el('ul');
        list.slice(0, all ? list.length : EACH).forEach((s, i) => items.append(el('li', {class: s.what ? null : 'wide'},
            s.what ? el('span', {class: isBadWord(s.what) ? 'bad' : 'dim'},
                        i && list[i - 1].what === s.what ? '' : s.what) : null,
            s.program >= 0 ? el('button', {class: 'code', onclick: () => show(s, TAB_OF[title])}, s.name) : el('span', {class: 'code'}, s.name))));
        if (list.length > EACH) items.append(el('li', {class: 'wide'}, el('button', {class: 'dim', 'data-group': groupOf.get(title), onclick: () => {
            if (all) state.whole.delete(title); else state.whole.add(title);
            replace(section, did(), button);
        }}, all ? 'Show fewer' : `Show ${list.length - EACH} more`)));
        box.append(el('div', null, el('h3', null, title), items));
    }
    return section;
}

const TAB_OF = {'Network': 'net', 'Environment variables': 'vars'};

/* Goes to the program and the moment of a difference. */
function show(f, tab) {
    for (let i = programs[f.program].up; i >= 0; i = programs[i].up) state.folded.delete(i);
    state.only = false;
    find('');
    search.value = '';
    state.rows = Math.max(state.rows, visible().indexOf(f.program) + 50);
    const times = f.at.filter(t => t !== null);
    if (times.some(t => t < state.from || t > state.to)) zoom(0, end);
    state.open.set(f.program, two ? 'diff' : tab || 'files');
    draw();
    const row = rows.querySelector('[data-program="' + f.program + '"]');
    row.scrollIntoView({block: 'center', behavior: matchMedia('(prefers-reduced-motion: reduce)').matches ? 'auto' : 'smooth'});
    row.classList.add('flash');
    row.querySelector('.title').focus({preventScroll: true});
    setTimeout(() => row.classList.remove('flash'), 1700);
}

/* ---- Time ---- */

const place = t => (t - state.from) / (state.to - state.from) * 100;

function zoom(from, to) {
    const least = end / 5000;
    if (to - from < least) { const middle = (from + to) / 2; from = middle - least / 2; to = middle + least / 2; }
    state.from = Math.max(0, Math.min(from, end - least));
    state.to = Math.min(end, Math.max(to, state.from + least));
}

/* From a quarter of a minute to a day people do not count in tens. */
const STEPS = [15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600, 43200, 86400].map(s => s * 1e6);

function ticks() {
    const rough = (state.to - state.from) / Math.max(2, Math.min(6, Math.floor(scale.clientWidth / 110)));
    const power = Math.pow(10, Math.floor(Math.log10(rough))), list = [];
    const step = rough > 10e6 && STEPS.find(n => n >= rough) || [1, 2, 5, 10].map(n => n * power).find(n => n >= rough);
    for (let n = Math.ceil(state.from / step); n * step < state.to; n++) list.push(n * step);
    list.step = step;
    return list;
}

/* All in the same unit, and exact enough to tell them apart. */
function tickName(t, step) {
    if (state.to >= 120e6) {
        const minutes = Math.floor(t / 60e6 + 1e-9), hours = Math.floor(minutes / 60), seconds = Math.max(0, t / 1e6 - minutes * 60);
        const digits = Math.max(0, Math.ceil(Math.log10(1e6 / step) - 1e-9));
        return [hours && hours + ' h', (minutes % 60 || !hours && step >= 60e6) && minutes % 60 + ' min',
                step < 60e6 && seconds.toFixed(digits) + ' s'].filter(Boolean).join(' ');
    }
    const unit = state.to < 1e6 ? 1000 : 1e6;
    return (t / unit).toFixed(Math.max(0, Math.ceil(Math.log10(unit / step) - 1e-9))) + (unit === 1000 ? ' ms' : ' s');
}

/*
 * How busy a program was, in 64 parts of its life: solid where it did much, pale where it waited
 * for others. Three steps are enough to see that.
 */
function busy(parts) {
    const shapes = ['', '', ''];
    [...parts].forEach((level, i) => { if (level > 0) shapes[level - 1] += `M${i} 0h1.05v1h-1.05z`; });
    return svg('svg', {viewBox: '0 0 64 1', preserveAspectRatio: 'none', 'aria-hidden': 'true'},
               ...shapes.map((d, i) => svg('path', {d, 'fill-opacity': [.42, .7, 1][i]})));
}

function lane(p, i) {
    const run = p.runs[i];
    const box = el('div', {class: 'lane' + (two ? ' ' + sides[i] : '')});
    if (!run || run.end < state.from || run.start > state.to) return box;
    const left = place(run.start), right = place(run.end);
    const span = el('div', {class: 'span'}, busy(run.busy));
    span.style.color = color(p, i);
    span.style.left = left + '%';
    span.style.width = right - left + '%';
    /* It is cut off at the borders of the shown part, but how long it took stays in sight. */
    box.append(el('div', {class: 'clip'}, span));
    const long = el('span', {class: 'long'}, duration(run.end - run.start));
    long.style.left = `calc(${Math.min(right, 100)}% + 14px)`;
    box.append(long);
    return box;
}

/* Shows where a difference is in both runs: its marks grow, and a line leads from one to the other. */
function point(index) {
    for (const node of rows.querySelectorAll('[data-finding]')) node.classList.toggle('on', node.dataset.finding === String(index));
}

function marks(p) {
    const nodes = [];
    for (const f of p.marks) {
        const parts = two ? halves(f) || ['', ''] : [f.what];
        const at = f.at.map(t => t === null || t < state.from || t > state.to ? null : place(t));
        if (two && at[0] !== null && at[1] !== null) {
            const link = svg('svg', {class: 'link', viewBox: '0 0 100 40', preserveAspectRatio: 'none', 'aria-hidden': 'true'},
                             svg('line', {x1: at[0], y1: 12, x2: at[1], y2: 28}));
            link.dataset.finding = notable.indexOf(f);
            nodes.push(link);
        }
        at.forEach((x, i) => {
            if (x === null) return;
            const dot = el('div', {class: 'dot' + (isBadWord(parts[i]) ? ' no' : '')});
            dot.style.left = x + '%';
            dot.style.top = (two ? [12, 28][i] : 15) + 'px';
            dot.dataset.finding = notable.indexOf(f);
            nodes.push(dot);
        });
    }
    return nodes;
}

/* ---- One program ---- */

const TABS = [['diff', 'Different'], ['files', 'Files'], ['net', 'Network'], ['vars', 'Variables']];
const MOST = 300;

function entries(p, tab) {
    let list = tab === 'diff' ? [...p.files, ...p.net, ...p.vars].filter(differs) : p[tab];
    if (found) list = list.filter(e => found[e[0]]);
    const matter = list.filter(e => e[1]);
    /* What matters is in the list of differences already. */
    if (tab === 'diff') return {list: state.noise ? list : [], hidden: state.noise ? 0 : list.length};
    return {list: state.noise ? list : matter, hidden: state.noise ? 0 : list.length - matter.length};
}

function word(what, i) {
    if (!what) return el('td', {class: 'dim'}, two ? 'not used' : '');
    return el('td', {class: isBadWord(what.word) ? 'bad' : null}, what.word,
              what.time === null ? null : el('span', {class: 'at num'}, duration(what.time)));
}

/* A difference of this program looks like the entries below it. */
function difference(f) {
    const parts = halves(f);
    return el('tr', {class: 'other'}, el('td', {class: 'code'}, marked(nameOf(f))),
        parts ? parts.map((text, i) => word(text && {word: text, time: f.at[i]}, i)) : el('td', {colspan: 2}, f.what));
}

function facts(p) {
    const list = el('dl', {class: 'facts' + (two && p.runs[0] && p.runs[1] ? ' both' : '')});
    const both = p.runs.filter(Boolean);
    const add = (name, get, code) => {
        const values = both.map(get);
        if (values.every(v => !v)) return;
        list.append(el('dt', null, name));
        if (values.every(v => v === values[0])) list.append(el('dd', {class: 'same' + (code ? ' code' : '')}, values[0]));
        else values.forEach((v, i) => list.append(el('dd', {class: code ? 'code' : null}, key(i), ' ', v || 'none')));
    };
    add('Command', r => r.command, true);
    add('Program', r => r.path, true);
    add('Started by way of', r => (r.via || []).join(', '), true);
    add('Result', r => ending(r));
    add('Time', r => `${duration(r.end - r.start)}, from ${duration(r.start)} to ${duration(r.end)}`);
    return list;
}

function details(p, i) {
    const tabs = TABS.filter(t => t[0] !== 'diff' || two);
    let tab = state.open.get(i);
    if (!tabs.some(t => t[0] === tab)) tab = tabs[0][0];
    const {list, hidden} = entries(p, tab);
    const marks = tab === 'diff' ? p.marks.filter(f => !state.query || f.name.toLowerCase().includes(state.query)) : [];
    const told = new Set(two ? p.marks.map(f => f.name) : []);
    const amount = id => entries(p, id).list.length + (id === 'diff' ? p.marks.length : 0);
    const box = el('div', {class: 'more-of'}, facts(p), el('div', {class: 'tabs', role: 'tablist'},
        tabs.map(([id, title]) => el('button', {role: 'tab', 'aria-selected': id === tab ? 'true' : 'false', 'data-key': `tab-${i}-${id}`,
            onclick: () => { state.open.set(i, id); draw(); }}, title + ' ', el('span', {class: 'num dim'}, amount(id).toLocaleString('en'))))));
    if (!list.length && !marks.length) {
        box.append(el('div', {class: 'empty'}, state.query ? 'Nothing here matches the search' + (hidden ? ', except for what hardly ever matters.' : '.') :
            hidden ? 'Nothing that matters. Turn on "Show everything" to see the rest.' : 'Nothing.'));
    } else {
        box.append(el('div', {class: 'scroll'}, el('table', {class: 'list'},
            el('thead', null, el('tr', null, el('th', null, {diff: 'What', files: 'File', net: 'Address', vars: 'Variable'}[tab]),
               two ? [el('th', null, key(0)), el('th', null, key(1))] : el('th', null, 'What happened'))),
            el('tbody', null, marks.map(difference), list.slice(0, MOST).filter(e => !(tab === 'diff' && told.has(names[e[0]]))).map(e =>
               el('tr', {class: told.has(names[e[0]]) ? 'other' : null},
                  el('td', {class: 'code'}, marked(names[e[0]])), runs.map((r, k) => word(seen(e, k), k))))))));
        if (list.length > MOST) box.append(el('div', {class: 'empty'}, `The first ${MOST} of ${list.length.toLocaleString('en')}. Search to find the others.`));
    }
    if (hidden && (list.length || marks.length)) box.append(el('div', {class: 'empty'}, count(hidden, 'more hardly ever matters', 'more hardly ever matter') + '.'));
    if (p.dropped) box.append(el('div', {class: 'empty'}, `${p.dropped.toLocaleString('en')} more of this program are not in this report, because it would be too large.`));
    return box;
}

/* ---- Rows ---- */

function isMatch(p, all = state.noise) {
    const q = state.query;
    return (p.name + ' ' + p.args).toLowerCase().includes(q) ||
           [p.files, p.net, p.vars].some(l => l.some(e => (all || e[1]) && found[e[0]]));
}

/* Programs that are shown, with all that lead to them. */
function visible() {
    const wanted = new Set(), list = [];
    programs.forEach((p, i) => {
        if ((state.only && !p.different) || (state.query && !isMatch(p))) return;
        for (let k = i; k >= 0 && !wanted.has(k); k = programs[k].up) wanted.add(k);
    });
    const filtered = state.only || state.query;
    const walk = i => {
        if (!wanted.has(i)) return;
        list.push(i);
        if (filtered || !state.folded.has(i)) children[i].forEach(walk);
    };
    programs.forEach((p, i) => { if (p.up < 0) walk(i); });
    return list;
}

function fold(i) {
    if (state.folded.has(i)) state.folded.delete(i); else state.folded.add(i);
    draw();
}

function toggle(i) {
    if (state.open.has(i)) state.open.delete(i); else state.open.set(i, two && programs[i].different ? 'diff' : 'files');
    draw();
}

function row(i, grid) {
    const p = programs[i], many = children[i].length > 0;
    const time = el('div', {class: 'time'}, el('div', {class: 'plot'},
        grid.map(t => { const g = el('div', {class: 'grid'}); g.style.left = place(t) + '%'; return g; }),
        runs.map((r, k) => lane(p, k)), marks(p)));
    const tags = [];
    if (p.missing) tags.push(el('span', {class: 'tag diff', title: 'only in ' + letters[p.runs[0] ? 0 : 1]}, el('span', {class: 'words'}, 'only in '), letters[p.runs[0] ? 0 : 1]));
    p.runs.forEach((r, k) => { if (r && r.bad) tags.push(el('span', {class: 'tag bad'}, two ? letters[k] + ' ' : '', '\u2715 ', r.result.replace(/^(exit code|killed by) /, ''))); });
    const away = p.runs.every(r => !r || r.end < state.from || r.start > state.to);
    return el('div', {class: 'row' + (state.open.has(i) ? ' open' : '') + (away ? ' away' : ''), 'data-program': i, onclick: () => toggle(i)},
        el('div', {class: 'names'}, el('div', {class: 'name'},
            Array.from({length: p.depth}, () => el('span', {class: 'guide'})),
            el('button', {class: 'fold' + (many ? '' : ' leaf'), tabindex: -1, 'data-key': 'fold-' + i, 'aria-label': 'Programs it started', 'aria-expanded': state.folded.has(i) ? 'false' : 'true',
                          onclick: e => { e.stopPropagation(); fold(i); }},
               svg('svg', {width: 8, height: 10, viewBox: '0 0 8 10', fill: 'currentColor'}, svg('path', {d: 'M1 0l6 5-6 5z'}))),
            el('button', {class: 'title', 'data-key': 'row-' + i, 'aria-expanded': state.open.has(i) ? 'true' : 'false', title: (p.name + ' ' + p.args).slice(0, 500),
                          onclick: e => { e.stopPropagation(); toggle(i); }},
               el('b', null, marked(p.name)), ' ', el('span', null, marked(p.args.slice(0, 300)))),
            state.folded.has(i) ? el('span', {class: 'dim'}, ' +' + below(i)) : null,
            el('span', {class: 'tags'}, tags))),
        time);
}

const below = i => children[i].reduce((n, c) => n + 1 + below(c), 0);

/* ---- The whole timeline ---- */

const search = el('input', {type: 'search', placeholder: 'Find a program, file, variable or host', 'aria-label': 'Search'});
const noise = el('input', {type: 'checkbox', onchange: () => { state.noise = noise.checked; draw(); }});
const rows = el('div', {class: 'rows'});
const scale = el('div', {class: 'plot'});
const back = el('button', {class: 'plain', hidden: true, onclick: () => { zoom(0, end); draw(); }}, 'Show all of the time');
const map = el('div', {class: 'plot', title: 'Drag to look at a part of the time'});
const now = el('span', {class: 'now', hidden: true});
const tip = el('div', {class: 'tip', hidden: true, role: 'tooltip'});

function overview() {
    /* Each run has a band of its own. */
    const lines = [], high = 46 / runs.length - (two ? 2 : 0);
    runs.forEach((_, k) => {
        const mine = programs.filter(p => p.runs[k]), step = Math.min(5, high / Math.max(1, mine.length));
        mine.forEach((p, n) => {
            const r = p.runs[k];
            lines.push(svg('rect', {x: r.start / end * 1000, width: Math.max(1.5, (r.end - r.start) / end * 1000),
                                    y: 4 + k * (high + 4) + n * step, height: Math.max(.7, step * .75), fill: color(p, k)}));
        });
    });
    const shade = (left, width) => { const s = el('div', {class: 'shade'}); s.style.left = left + '%'; s.style.width = width + '%'; return s; };
    const edge = x => { const s = el('div', {class: 'edge'}); s.style.left = x + '%'; return s; };
    const from = state.from / end * 100, to = state.to / end * 100, whole = state.from === 0 && state.to === end;
    map.replaceChildren(svg('svg', {viewBox: '0 0 1000 54', preserveAspectRatio: 'none', 'aria-hidden': 'true'}, ...lines),
                        ...(whole ? [] : [shade(0, from), shade(to, 100 - to), edge(from), edge(to)]));
}

function draw() {
    const grid = ticks(), focus = rows.contains(document.activeElement) ? document.activeElement.dataset.key : null;
    const list = visible();
    overview();
    back.hidden = state.from === 0 && state.to === end;
    scale.replaceChildren(...grid.map(t => { const s = el('span', {class: 'tick'}, tickName(t, grid.step)); s.style.left = place(t) + '%'; return place(t) < 95 ? s : ''; }), now);
    rows.replaceChildren(...list.slice(0, state.rows).flatMap(i => [row(i, grid), state.open.has(i) ? details(programs[i], i) : '']));
    if (list.length > state.rows) {
        const left = list.length - state.rows;
        rows.append(el('button', {class: 'next', onclick: () => {
            const first = state.rows;
            state.rows += MOST_ROWS;
            draw();
            rows.querySelectorAll('.title')[first].focus({preventScroll: true});
        }},
                       `Show ${Math.min(MOST_ROWS, left).toLocaleString('en')} more of ${count(left, 'program')}`));
    }
    const quietly = state.query && !state.noise ? programs.filter(p => (!state.only || p.different) && !isMatch(p) && isMatch(p, true)).length : 0;
    if (quietly) {
        rows.append(el('div', {class: 'empty'}, count(quietly, 'more program matches', 'more programs match') + ', but only in what hardly ever matters. ',
                       el('button', {class: 'plain', onclick: () => { noise.checked = state.noise = true; draw(); search.focus(); }}, 'Show everything')));
    }
    if (data.hidden) rows.append(el('div', {class: 'empty'}, count(data.hidden, 'more program is', 'more programs are') + ' not in this report, because it would be too large.'));
    if (!list.length && !quietly) rows.append(el('div', {class: 'empty'}, state.query ? 'No program, file, variable or host matches.' : 'No program was different.'));
    const same = focus && rows.querySelector(`[data-key="${focus}"]`);
    if (same) same.focus({preventScroll: true});
}

function trace() {
    const different = programs.filter(p => p.different).length;
    const pick = (text, only) => el('button', {'aria-pressed': state.only === only ? 'true' : 'false', onclick: e => {
        state.only = only;
        for (const b of e.currentTarget.parentNode.children) b.setAttribute('aria-pressed', b === e.currentTarget ? 'true' : 'false');
        draw();
    }}, text);
    const swatch = (...levels) => svg('svg', {width: 27, height: 10}, ...levels.map((o, i) => svg('rect', {x: i * 27 / levels.length, y: 0, width: 27 / levels.length, height: 10, fill: 'var(--ink-2)', 'fill-opacity': o})));
    const bar = el('div', {class: 'bar'}, search,
        two ? el('span', {class: 'pick'}, pick('All programs', false), pick(different + ' different', true)) : null,
        el('label', {class: 'check'}, noise, 'Show everything'),
        back,
        el('span', {class: 'legend'}, el('span', null, swatch(.42, .7, 1), 'reads, writes, connects'), el('span', null, swatch(.17), 'nothing seen'),
           notable.some(f => f.program >= 0) ? el('span', null, svg('svg', {width: 12, height: 12, viewBox: '0 0 12 12'}, svg('path', {d: 'M6 0l6 6-6 6-6-6z', fill: 'var(--ink)'})), two ? 'difference' : 'network') : null));
    const grip = el('div', {class: 'grip', title: 'Drag to change the width'});
    const box = el('div', {class: 'trace' + (two ? ' two' : '')}, bar, el('div', {class: 'rows'}, el('div', {class: 'overview'}, map),
        el('div', {class: 'ruler'}, el('div', {class: 'names'}, count(programs.length + (data.hidden || 0), 'program')), el('div', {class: 'time'}, scale)), rows, grip));
    drags(map, grip, box);
    return el('section', null, el('h2', null, 'Timeline'), box);
}

/* ---- Mouse and keyboard ---- */

function drags(map, grip, box) {
    map.addEventListener('pointerdown', e => {
        const area = map.getBoundingClientRect(), at = x => Math.max(0, Math.min(1, (x - area.left) / area.width)) * end;
        const start = at(e.clientX);
        let last = e.clientX;
        map.setPointerCapture(e.pointerId);
        const move = m => {
            last = m.clientX;
            if (Math.abs(last - e.clientX) > 3) { zoom(Math.min(start, at(last)), Math.max(start, at(last))); overview(); }
        };
        map.addEventListener('pointermove', move);
        /* It also comes if the system takes the pointer away. */
        map.addEventListener('lostpointercapture', () => {
            map.removeEventListener('pointermove', move);
            if (Math.abs(last - e.clientX) <= 3) zoom(0, end);
            draw();
        }, {once: true});
    });
    grip.addEventListener('pointerdown', e => {
        const area = box.getBoundingClientRect();
        grip.setPointerCapture(e.pointerId);
        grip.classList.add('on');
        const move = m => document.documentElement.style.setProperty('--names', Math.max(15, Math.min(70, (m.clientX - area.left) / area.width * 100)) + '%');
        grip.addEventListener('pointermove', move);
        grip.addEventListener('lostpointercapture', () => { grip.removeEventListener('pointermove', move); grip.classList.remove('on'); }, {once: true});
    });
}

function tell(e, ...content) {
    tip.replaceChildren(...content);
    tip.hidden = false;
    const w = tip.offsetWidth, h = tip.offsetHeight;
    tip.style.left = Math.max(8, Math.min(innerWidth - w - 8, e.clientX + 14)) + 'px';
    tip.style.top = (e.clientY + h + 24 > innerHeight ? e.clientY - h - 12 : e.clientY + 16) + 'px';
}

/* What a program did at about this time. */
function around(p, i, time, within) {
    const list = [];
    for (const what of [p.files, p.net, p.vars]) {
        for (const entry of what) {
            const s = seen(entry, i);
            if (s && Math.abs(s.time - time) <= within) list.push({quiet: 1 - entry[1], away: Math.abs(s.time - time), word: s.word, name: names[entry[0]]});
        }
    }
    return list.sort((a, b) => a.quiet - b.quiet || a.away - b.away);
}

rows.addEventListener('pointermove', e => {
    const time = e.target.closest('.time') && e.target.closest('.time').firstChild, line = e.target.closest('.row');
    const mark = e.target.closest('.dot');
    point(mark ? mark.dataset.finding : -1);
    if (!time || !line) { tip.hidden = now.hidden = true; return; }
    const area = time.getBoundingClientRect(), part = Math.max(0, Math.min(1, (e.clientX - area.left) / area.width));
    now.hidden = false;
    now.style.left = part * 100 + '%';
    now.textContent = duration(state.from + part * (state.to - state.from));
    const p = programs[line.dataset.program];
    if (mark) {
        const f = notable[mark.dataset.finding], parts = two ? halves(f) : null;
        tell(e, el('div', {class: 'code'}, f.name), el('table', null, parts ? parts.map((text, i) => el('tr', null,
            el('td', null, el('span', {class: 'stroke ' + sides[i]}), ' ' + letters[i]), el('td', null, text || 'no'),
            el('td', {class: 'dim num'}, f.at[i] === null ? '' : duration(f.at[i])))) : el('tr', null, el('td', null, f.what))));
        return;
    }
    tell(e, el('div', {class: 'code'}, (p.name + ' ' + p.args).slice(0, 160)), el('table', null, p.runs.map((r, i) => r && el('tr', null,
        two ? el('td', null, el('span', {class: 'stroke ' + sides[i]}), ' ' + letters[i]) : null,
        el('td', {class: 'num'}, duration(r.end - r.start)), el('td', null, ending(r)),
        el('td', {class: 'dim num'}, count(r.events, 'event'))))),
        ...what(p, line, e, state.from + part * (state.to - state.from), (state.to - state.from) / area.width * 5));
});

function what(p, line, e, time, within) {
    const i = two && e.clientY - line.getBoundingClientRect().top > 20 ? 1 : 0;
    const run = p.runs[i];
    if (!run || time < run.start - within || time > run.end + within) return [];
    const list = around(p, i, time, within);
    if (!list.length) return [];
    return [el('ul', null, list.slice(0, 4).map(({word, name}) => el('li', null, el('span', {class: isBadWord(word) ? 'bad' : 'dim'}, word + ' '), el('span', {class: 'code'}, name.slice(-90)))),
               list.length > 4 ? el('li', {class: 'dim'}, `and ${list.length - 4} more`) : null)];
}
rows.addEventListener('pointerleave', () => { tip.hidden = now.hidden = true; point(-1); });

document.addEventListener('keydown', e => {
    if (e.key === 'Escape') {
        if (state.query) { search.value = ''; find(''); } else if (state.open.size) state.open.clear(); else zoom(0, end);
        draw();
        return;
    }
    if (e.target === search) return;
    if (e.key === '/') { e.preventDefault(); search.focus(); return; }
    const line = e.target.closest && e.target.closest('.row');
    if (!line) return;
    const i = Number(line.dataset.program), all = [...rows.querySelectorAll('.row')], at = all.indexOf(line);
    const move = {ArrowDown: at + 1, ArrowUp: at - 1}[e.key];
    if (move !== undefined && all[move]) { e.preventDefault(); all[move].querySelector('.title').focus(); }
    if (e.key === 'ArrowLeft' && children[i].length && !state.folded.has(i)) fold(i);
    if (e.key === 'ArrowRight' && state.folded.has(i)) fold(i);
});

let resized = 0;
addEventListener('resize', () => { clearTimeout(resized); resized = setTimeout(draw, 100); });

let waiting = 0;
search.addEventListener('input', () => {
    clearTimeout(waiting);
    waiting = setTimeout(() => { find(search.value.trim().toLowerCase()); state.rows = MOST_ROWS; draw(); }, 120);
});

/* ---- What could not be seen ---- */

function unseen() {
    const items = data.gaps.flatMap((lines, i) => lines.map(line => el('li', null, two ? [key(i), ' '] : null, line)));
    if (!items.length) return null;
    return el('section', {class: 'unseen'}, el('h2', null, 'What Runtell could not see'), el('ul', null, items));
}

const notes = [...data.notes, data.left ? 'Left out above, because it hardly ever matters: ' + data.left + '.' : ''].filter(Boolean);
page.replaceChildren(...[...head(), differences(), did(), notes.length ? el('div', {class: 'note'}, notes.map(n => el('p', null, n))) : null, trace(), unseen()].filter(Boolean));
document.body.append(tip);
draw();
})();
