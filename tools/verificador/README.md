# Verificador

Roda no computador o código convertido do jogo e o original (interpretado) lado a lado e compara a memória quadro a quadro.

```bash
bash tools/verificador/faz_host.sh          # compila (depois de build_romfs.py)
cd tools/verificador
cp ct ctv; python3 varre.py 0 1C0 500 3     # entra em todos os mapas com botões sorteados
```

`CT_LANG=1` faz a mesma varredura em português. Cada linha impressa é um mapa com diferença ou parada; quando o original para no mesmo ponto, a parada é do próprio jogo.
