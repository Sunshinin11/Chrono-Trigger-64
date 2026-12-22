// uso: ares-test cstat.js ROM ESPERA_S JANELA_S : amostra (a cada 10 ms emulados) os contadores de cache do CPU; as linhas [WIN]
// do jogo (a cada 60 quadros) entram intercaladas no stdout, o que permite medir por janela de 60 quadros (tools/cstat.py)
const [rom, w, secs] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
ares.wait(Number(w));
const n = Math.round(Number(secs) / 0.01);
for (let i = 0; i < n; i++) {
  ares.wait(0.01);
  const s = ares.cpuCacheStats();
  console.log("[C] " + s.cpuCycles + " " + s.icacheHits + " " + s.icacheMisses);
}
