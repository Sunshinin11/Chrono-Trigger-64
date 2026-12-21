// uso: ares-test until.js ROM REGEX [MAXSEG]  -- roda ate o log casar REGEX
const [rom, rx, mx] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
const re = new RegExp(rx);
for (let i = 0; i < Number(mx || 400); i++) { ares.wait(1); if (re.test(String(ares.log()))) break; }
ares.wait(2);
