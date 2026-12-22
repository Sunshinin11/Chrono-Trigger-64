// uso: ares-test pcprof.js ROM ESPERA_S JANELA_S SAIDA   (histograma de ciclos por endereco de instrucao, janela em tempo emulado)
const [rom, w, secs, out] = ares.args;
ares.setHomebrew(true); ares.setRenderer("none"); ares.loadRom(rom); ares.resume();
ares.wait(Number(w));
ares.cpuProfileStart(); ares.pcHistStart();
ares.wait(Number(secs));
ares.pcHistWrite(out);
ares.wait(1);
