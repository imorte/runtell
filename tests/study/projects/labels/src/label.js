const uuidv4 = require('uuid/v4');

function label(order) {
    return { id: uuidv4(), text: `${order.name} x${order.count}` };
}

module.exports = { label };
