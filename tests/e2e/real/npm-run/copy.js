const fs = require("fs");

fs.writeFileSync("output.txt", fs.readFileSync("input.txt"));
fs.mkdirSync("made");
fs.renameSync("output.txt", "made/output.txt");
console.log("copied");
