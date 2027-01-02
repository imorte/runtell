const test = require('node:test');
const assert = require('node:assert');
const { label } = require('../src/label');

test('a label has an id and a text', () => {
    const made = label({ name: 'tea', count: 2 });
    assert.match(made.id, /^[0-9a-f-]{36}$/);
    assert.strictEqual(made.text, 'tea x2');
});
