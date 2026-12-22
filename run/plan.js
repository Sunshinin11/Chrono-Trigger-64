// uso: ares-test plan.js ROM PREFIXO "PLANO"   -- jogo pelo controle virtual do ares (sem flags no ROM).
// Plano: itens separados por virgula: wN = espera N s; s = captura; Botao:T = segura Botao por T s (ex.: Start:0.3, A:0.2, Down:0.5)
const [rom, out, plan] = ares.args;
ares.setHomebrew(true); ares.setRenderer("angrylion"); ares.loadRom(rom); ares.resume();
const c = ares.controller(1);
let n = 0;
for (const it of String(plan).split(",")) {
  if (!it) continue;
  if (it[0] === "w") ares.wait(Number(it.slice(1)));
  else if (it === "s") { ares.screenshot().save(out + "_" + String(n++).padStart(3, "0") + ".png"); }
  else { const [b, t] = it.split(":"); c.hold(b); ares.wait(Number(t || 0.2)); c.release(b); ares.wait(0.3); }
}
const lg = String(ares.log()).split("\n").filter(l => /PSXHW|UNRES|CRASH|assert|NATIVE_DIAG/.test(l));
console.log(lg.slice(-40).join("\n"));
