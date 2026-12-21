// Harness de paridade Frente 2+ — roda uma ROM headless no ares-test e extrai cada
// linha [NATIVE_DIAG] (emitida a cada 60 quadros por hal_native_rt.c) ate N checkpoints
// ou MAXSEG segundos de wall-clock (watchdog), imprimindo uma linha JSON por checkpoint
// em stdout para diff externo entre builds (antes/depois de remover uma camada de emulacao).
//
// uso: ares-test diag_checkpoints.js ROM N_CHECKPOINTS [MAXSEG]
//
// saida (stdout, uma linha JSON por checkpoint que apareceu no log):
//   {"frames":60,"avg_ms":...,"worst_ms":...,"over16":...,"logic_ms":...,"draw_ms":...,
//    "prims":...,"uploads":...,"wram_hash":"XXXXXXXX","source":"ares-64"}
//
// Rotulo de fonte: SEMPRE "ares-64" (nunca "hardware real") — isto roda no emulador.
const [rom, nCheckArg, maxSegArg] = ares.args;
const nCheck = Number(nCheckArg || 10);
const maxSeg = Number(maxSegArg || 600);

ares.setHomebrew(true);
ares.setRenderer("none");
ares.loadRom(rom);
ares.resume();

const re = /^\[NATIVE_DIAG\] frames=(\d+) avg=([\d.]+)ms worst=([\d.]+)ms over16=(\d+) logic=([\d.]+)ms draw=([\d.]+)ms prims=(\d+) uploads=(\d+) wram_hash=([0-9A-Fa-f]+)/;

let seen = 0;
ares.onLog((line) => {
  if (seen >= nCheck) return;
  const m = re.exec(line);
  if (!m) return;
  seen++;
  console.log(JSON.stringify({
    frames: Number(m[1]),
    avg_ms: Number(m[2]),
    worst_ms: Number(m[3]),
    over16: Number(m[4]),
    logic_ms: Number(m[5]),
    draw_ms: Number(m[6]),
    prims: Number(m[7]),
    uploads: Number(m[8]),
    wram_hash: m[9].toUpperCase().padStart(8, "0"),
    source: "ares-64"
  }));
});

const t0 = Date.now();
while (seen < nCheck && (Date.now() - t0) / 1000 < maxSeg) {
  ares.wait(0.25);
}
ares.onLog(null);
