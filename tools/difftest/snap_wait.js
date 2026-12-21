// uso: ares-test snap.js ROM PREFIXO  -- espera [SNAP_PRE]/[SNAP_POS] e despeja RDRAM (diagnostico)
const [rom, out] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
function grab(tag) {
  for (let i = 0; i < 3000; i++) {
    ares.wait(0.1);
    const m = String(ares.log()).match(new RegExp("\\[SNAP_" + tag + "\\] ram=(\\w+) scr=(\\w+) regs=(\\w+) ct=(\\w+) ctsz=(\\d+) p=(\\w+)"));
    if (m) {
      ares.readMem(parseInt(m[1], 16), 0x200000, out + "_" + tag + "_ram.bin");
      ares.readMem(parseInt(m[2], 16), 0x400, out + "_" + tag + "_scr.bin");
      ares.readMem(parseInt(m[3], 16), 136, out + "_" + tag + "_regs.bin");
      ares.readMem(parseInt(m[4], 16), parseInt(m[5]), out + "_" + tag + "_ct.bin");
      return true;
    }
  }
  return false;
}
grab("PRE"); ares.wait(3); grab("POS");
