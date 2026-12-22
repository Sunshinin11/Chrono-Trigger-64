// uso: ares-test plantrace.js ROM PREFIXO "PLANO" ["QUADRO:SEG:NOME,..."] : como planwin.js (wN espera, s captura, Botao:T segura), e liga o traco de execucao do CPU
// (para o simulador de icache; nome que comeca com 'pc' grava o histograma de ciclos por PC, pcmap.py) quando a ultima linha [WIN] do jogo passa de QUADRO, por SEG segundos emulados, em PREFIXO_NOME.trc. Imprime [WIN]/[OVL].
const [rom, out, plan, trs] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
const c = ares.controller(1);
let n = 0;
const trig = String(trs || "").split(",").filter(x => x).map(x => { const [f, s, nm] = x.split(":"); return {f: Number(f), s: Number(s), nm, state: 0, t: 0}; });
function lastFrame() { const lg = String(ares.log()); const m = lg.match(/\[WIN\] f=(\d+)/g); return m ? Number(m[m.length - 1].slice(8)) : 0; }
let now = 0;
function adv(dt) {
  ares.wait(dt); now += dt;
  for (const t of trig) {
    if (t.state === 1 && now >= t.t) { if (t.nm.startsWith("pc")) { ares.pcHistWrite(out + "_" + t.nm + ".hist"); console.log("[TRACE] " + t.nm + " perfil de PC gravado"); } else { const st = ares.cpuTraceStop(); console.log("[TRACE] " + t.nm + " " + JSON.stringify(st)); } t.state = 2; }
  }
  for (const t of trig) {
    if (t.state === 0 && lastFrame() >= t.f) { if (t.nm.startsWith("pc")) { ares.cpuProfileStart(); ares.pcHistStart(); } else ares.cpuTraceStart(out + "_" + t.nm + ".trc", {maxBytes: 400 * 1024 * 1024}); t.state = 1; t.t = now + t.s; console.log("[TRACE] inicio " + t.nm + " f>=" + t.f); }
  }
}
function waitS(s) { while (s > 0.001) { const d = Math.min(0.5, s); adv(d); s -= d; } }
for (const it of String(plan).split(",")) {
  if (!it) continue;
  if (it[0] === "w") waitS(Number(it.slice(1)));
  else if (it === "s") { ares.setRenderer("angrylion"); ares.screenshot().save(out + "_" + String(n++).padStart(3, "0") + ".png"); }
  else { const [b, d] = it.split(":"); c.hold(b); waitS(Number(d || 0.2)); c.release(b); waitS(0.3); }
}
const lg = String(ares.log()).split("\n");
console.log(lg.filter(l => /WIN\]|PADLOG|RDPWAIT|OVL\]|PSXHW|UNRES|CRASH|assert|SP\]/.test(l)).join("\n"));
