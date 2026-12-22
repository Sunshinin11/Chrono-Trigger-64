// uso: ares-test plansnap.js ROM PREFIXO "PLANO"  -- roda o plano de pad (como plan.js) e tira o snapshot [SNAP_PRE] (build com -DCT_DIAG_SNAPOVL=N [-DCT_DIAG_SNAPN=k]) assim que ele aparece; saida: PREFIXO_PRE_{ram,scr,regs,ct}.bin
const [rom, out, plan] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
const c = ares.controller(1);
let got = false;
function poll() {
  if (got) return;
  const m = String(ares.log()).match(/\[SNAP_PRE\] ram=(\w+) scr=(\w+) regs=(\w+) ct=(\w+) ctsz=(\d+) p=(\w+)/);
  if (m) {
    got = true; const tag = "PRE";
    ares.readMem(parseInt(m[1], 16), 0x200000, out + "_" + tag + "_ram.bin");
    ares.readMem(parseInt(m[2], 16), 0x400, out + "_" + tag + "_scr.bin");
    ares.readMem(parseInt(m[3], 16), 136, out + "_" + tag + "_regs.bin");
    ares.readMem(parseInt(m[4], 16), parseInt(m[5]), out + "_" + tag + "_ct.bin");
    console.log("GRABBED");
  }
}
function W(s) { let n = Math.round(s / 0.05); for (let i = 0; i < n; i++) { ares.wait(0.05); poll(); } }
for (const it of String(plan).split(",")) {
  if (!it) continue;
  if (it[0] === "w") W(Number(it.slice(1)));
  else { const [b, t] = it.split(":"); c.hold(b); W(Number(t || 0.2)); c.release(b); W(0.3); }
}
console.log("done grabbed=", got);
