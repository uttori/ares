// Each transition follows the numbered canvas draw in the wiki's verify-mana.cjs.
const events = [];
function press(start, end, bit) {
  events.push([start, bit], [end, bit]);
}
for (const start of [450, 950, 1150, 1400]) press(start, start + 15, 8); // Start
for (const start of [530, 600, 700, 850, 1050, 1250]) press(start, start + 15, 1); // B
press(1500, 1510, 1);
for (let n = 1700; n < 9200; n += 90) press(n, n + 10, 1);
press(8900, 8990, 128); // Right
press(9090, 9170, 32); // Down
// Coalesce simultaneous transitions into the complete SNES serial button mask.
const masks = new Map();
let held = 0;
for (const [frame, bit] of events.sort((a, b) => a[0] - b[0])) {
  held ^= bit;
  masks.set(frame, held);
}
module.exports = [...masks];
