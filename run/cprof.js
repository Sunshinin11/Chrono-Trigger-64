// uso: ares-test cprof.js ROM ESPERA_S JANELA_S SAIDA.json : perfil por funcao (so simbolos do ELF principal) com bytes de linha de cache
const [rom, w, secs, json] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
ares.wait(Number(w));
ares.cpuProfileStart();
ares.wait(Number(secs));
const rows = ares.cpuProfile();
ares.writeFile(json, JSON.stringify(rows));
ares.wait(1);
