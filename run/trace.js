// uso: ares-test trace.js ROM ESPERA_S JANELA_S SAIDA.trc : traco de execucao do CPU (para analise do icache)
const [rom, w, secs, out] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
ares.wait(Number(w));
ares.cpuTraceStart(out, {maxBytes: 600 * 1024 * 1024});
ares.wait(Number(secs));
const st = ares.cpuTraceStop();
console.log("[TRACE] " + JSON.stringify(st));
