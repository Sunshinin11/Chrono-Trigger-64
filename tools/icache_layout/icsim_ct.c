// Simulador do cache de instrucoes do VR4300 (16 KB, mapeamento direto, linhas de 32 B) para o CT64: modulo principal (grupo 0, endereco
// fixo) + overlays DSO (grupos 1.., base escolhida). Para uma ordem de secoes .text por grupo, conta as recargas sobre os tracos do ares-64 e
// procura (recozimento simulado) as ordens e as bases dos DSO que minimizam a soma ponderada.
//   icsim_ct BASE nomes_cenas_pesos...     eval     : recargas com a ordem natural
//   icsim_ct BASE opt SEGUNDOS SEMENTE cena:peso... : busca; grava BASE.best  (linhas "g idx idx ..." e "base g linhas")
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <math.h>
typedef struct { uint32_t g, sz, al, real, mov, pad; } Sec;
static uint32_t N, NG; static Sec *S;
static uint32_t gbase[16]; static char gname[16][32];
typedef struct { char name[32]; uint32_t M, dg; uint32_t *rs, *r0, *r1; double w; uint64_t base_miss; } Scn;
static Scn scn[16]; static int nscn;
static void *rd(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); } fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET); void *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(1); fclose(f); return b; }
// lista por grupo
static int *L[16]; static int nL[16]; static uint32_t bpad[16]; // bpad: linhas (32 B) somadas a base 0x80000000 do DSO (so importa mod 512)
static uint32_t *addr; static uint8_t *inL;
static const uint32_t TEXT0 = 0x80000400;
static void layout(int g)
{
	uint32_t cur = g == 0 ? TEXT0 + 0x80 : 0x80000000u + bpad[g] * 32; cur = (cur + 15) & ~15u;
	for (int k = 0; k < nL[g]; k++) { int s = L[g][k]; uint32_t a = S[s].al ? S[s].al : 1; cur = (cur + a - 1) / a * a; addr[s] = cur; cur += S[s].sz; }
	for (uint32_t s = 0; s < N; s++) { if (S[s].g != (uint32_t)g || inL[s]) continue; uint32_t a = S[s].al ? S[s].al : 1; cur = (cur + a - 1) / a * a; addr[s] = cur; cur += S[s].sz; }
}
static uint32_t tags[512];
static uint64_t simulate(Scn *c)
{
	memset(tags, 0xff, sizeof tags); uint64_t miss = 0;
	for (uint32_t i = 0; i < c->M; i++)
	{
		uint32_t a0, a1;
		if (c->rs[i] == 0xffffffffu) { a0 = c->r0[i]; a1 = c->r1[i]; } else { a0 = addr[c->rs[i]] + c->r0[i]; a1 = addr[c->rs[i]] + c->r1[i]; }
		for (uint32_t l = a0 >> 5, e = (a1 - 1) >> 5; l <= e; l++) { uint32_t *t = &tags[l & 511]; if (*t != l) { *t = l; miss++; } }
	}
	return miss;
}
static uint64_t cmiss[16];
static double total(int changedg)   // recalcula so cenas afetadas pelo grupo mudado (-1 = todas)
{
	double t = 0;
	for (int k = 0; k < nscn; k++)
	{
		Scn *c = &scn[k];
		if (changedg < 0 || changedg == 0 || (uint32_t)changedg == c->dg) cmiss[k] = simulate(c);
		t += c->w * (double)cmiss[k] / (double)c->base_miss;
	}
	return t;
}
static uint64_t rs_ = 88172645463325252ull;
static uint32_t rnd(void) { rs_ ^= rs_ << 13; rs_ ^= rs_ >> 7; rs_ ^= rs_ << 17; return (uint32_t)(rs_ >> 11); }
static double rndf(void) { return (rnd() & 0xFFFFFF) / 16777216.0; }
int main(int argc, char **argv)
{
	char p[512]; size_t n; snprintf(p, sizeof p, "%s.secs", argv[1]); uint8_t *b = rd(p, &n);
	N = ((uint32_t *)b)[0]; NG = ((uint32_t *)b)[1]; S = (Sec *)(b + 8); addr = calloc(N, 4); inL = calloc(N, 1);
	snprintf(p, sizeof p, "%s.groups", argv[1]); FILE *f = fopen(p, "r"); { char l[256]; while (fgets(l, sizeof l, f)) { int g; unsigned base; char nm[32] = "main"; sscanf(l, "%d %u %31s", &g, &base, nm); gbase[g] = base; snprintf(gname[g], 32, "%s", nm); } } fclose(f);
	int opt = !strcmp(argv[2], "opt"); int ai = opt ? 5 : 3;
	double secs = opt ? atof(argv[3]) : 0; if (opt) rs_ ^= (uint64_t)atoi(argv[4]) * 0x9E3779B97F4A7C15ull;
	for (; ai < argc; ai++)
	{
		char nm[64]; double w = 1; char *c = strchr(argv[ai], ':'); if (c) { *c = 0; w = atof(c + 1); } snprintf(nm, sizeof nm, "%s", argv[ai]);
		Scn *s = &scn[nscn++]; snprintf(s->name, 32, "%s", nm); snprintf(p, sizeof p, "%s.%s.runs", argv[1], nm); uint8_t *r = rd(p, &n);
		s->M = ((uint32_t *)r)[0]; s->dg = ((uint32_t *)r)[1]; s->w = w; s->rs = malloc(s->M * 4); s->r0 = malloc(s->M * 4); s->r1 = malloc(s->M * 4);
		for (uint32_t i = 0; i < s->M; i++) { memcpy(&s->rs[i], r + 8 + i * 12, 4); memcpy(&s->r0[i], r + 12 + i * 12, 4); memcpy(&s->r1[i], r + 16 + i * 12, 4); }
	}
	// base dos DSO como no traco (linhas mod 512)
	for (uint32_t g = 1; g < NG; g++) bpad[g] = ((gbase[g] - 0x80000000u) >> 5) & 511;
	// candidatas: secoes moveis executadas em alguma cena, na ordem natural
	uint8_t *ex = calloc(N, 1); for (int k = 0; k < nscn; k++) for (uint32_t i = 0; i < scn[k].M; i++) if (scn[k].rs[i] != 0xffffffffu) ex[scn[k].rs[i]] = 1;
	for (uint32_t g = 0; g < NG; g++) L[g] = malloc(N * sizeof(int));
	int *tr = malloc(N * sizeof(int));
	if (opt)   // lista inicial: arquivo opcional BASE.init (mesmo formato do .best), senao a ordem natural
	{
		snprintf(p, sizeof p, "%s.init", argv[1]); FILE *fi = fopen(p, "r");
		if (fi) { char *ln = malloc(1 << 20); while (fgets(ln, 1 << 20, fi)) { int g; char *t = strtok(ln, " \n"); if (!t) continue; if (!strcmp(t, "base")) { g = atoi(strtok(NULL, " \n")); bpad[g] = atoi(strtok(NULL, " \n")); continue; } g = atoi(t); while ((t = strtok(NULL, " \n"))) { int s = atoi(t); if (!inL[s]) { L[g][nL[g]++] = s; inL[s] = 1; } } } fclose(fi); }
	}
	for (uint32_t s = 0; s < N; s++) if (S[s].mov && ex[s] && !inL[s]) { L[S[s].g][nL[S[s].g]++] = s; inL[s] = 1; }
	for (uint32_t g = 0; g < NG; g++) layout(g);
	// validacao com a ordem natural (sem lista): enderecos do modelo contra os reais do .map
	{
		uint8_t sv[1]; (void)sv; int bad = 0; int *saveL[16]; int savenL[16];
		for (uint32_t g = 0; g < NG; g++) { saveL[g] = L[g]; savenL[g] = nL[g]; L[g] = malloc(4); nL[g] = 0; }
		memset(inL, 0, N); for (uint32_t g = 0; g < NG; g++) layout(g);
		for (uint32_t s = 0; s < N; s++) { uint32_t real = S[s].g == 0 ? S[s].real : 0x80000000u + (bpad[S[s].g] * 32 & 0) + S[s].real; if (S[s].g == 0 && addr[s] != real) { if (bad < 3) fprintf(stderr, "diverge main %u %x %x\n", s, addr[s], real); bad++; } if (S[s].g > 0 && (addr[s] - (0x80000000u + bpad[S[s].g] * 32)) != S[s].real) { if (bad < 6) fprintf(stderr, "diverge dso %u %x %x\n", s, addr[s] - (0x80000000u + bpad[S[s].g] * 32), S[s].real); bad++; } }
		printf("validacao do modelo na ordem natural: %d enderecos divergentes de %u\n", bad, N);
		for (uint32_t g = 0; g < NG; g++) { free(L[g]); L[g] = saveL[g]; nL[g] = savenL[g]; }
		memset(inL, 0, N); for (uint32_t g = 0; g < NG; g++) for (int k = 0; k < nL[g]; k++) inL[L[g][k]] = 1;
		for (uint32_t g = 0; g < NG; g++) layout(g);
	}
	// base: ordem natural completa de cada cena (para normalizar)
	{
		int *saveL[16]; int savenL[16]; uint32_t sbp[16];
		for (uint32_t g = 0; g < NG; g++) { saveL[g] = L[g]; savenL[g] = nL[g]; sbp[g] = bpad[g]; L[g] = malloc(4); nL[g] = 0; bpad[g] = g ? ((gbase[g] - 0x80000000u) >> 5) & 511 : 0; }
		memset(inL, 0, N); for (uint32_t g = 0; g < NG; g++) layout(g);
		for (int k = 0; k < nscn; k++) { scn[k].base_miss = 1; scn[k].base_miss = simulate(&scn[k]); printf("cena %-6s natural: recargas %llu (%u trechos)\n", scn[k].name, (unsigned long long)scn[k].base_miss, scn[k].M); }
		for (uint32_t g = 0; g < NG; g++) { free(L[g]); L[g] = saveL[g]; nL[g] = savenL[g]; bpad[g] = sbp[g]; }
		memset(inL, 0, N); for (uint32_t g = 0; g < NG; g++) for (int k = 0; k < nL[g]; k++) inL[L[g][k]] = 1;
		for (uint32_t g = 0; g < NG; g++) layout(g);
	}
	double cur = total(-1); printf("inicio (lista cheia, ordem natural ou .init): objetivo %.4f\n", cur);
	for (int k = 0; k < nscn; k++) printf("  %s %llu (%.1f%%)\n", scn[k].name, (unsigned long long)cmiss[k], 100.0 * cmiss[k] / scn[k].base_miss);
	if (!opt) return 0;
	// melhor
	int *bestL[16]; int bestn[16]; uint32_t bestbp[16]; double bestv = cur;
	for (uint32_t g = 0; g < NG; g++) { bestL[g] = malloc(N * sizeof(int)); memcpy(bestL[g], L[g], nL[g] * sizeof(int)); bestn[g] = nL[g]; bestbp[g] = bpad[g]; }
	long tot = 0; for (uint32_t g = 0; g < NG; g++) tot += nL[g];
	clock_t t0 = clock(); long it = 0, acc = 0; double T0 = 0.004;
	uint64_t sc[16]; 
	while (1)
	{
		double el = (double)(clock() - t0) / CLOCKS_PER_SEC; if (el > secs) break;
		double T = T0 * (1.0 - el / secs) + 1e-5;
		// escolhe o grupo proporcional ao tamanho da lista
		long r = rnd() % tot; uint32_t g = 0; while (r >= nL[g]) { r -= nL[g]; g++; }
		int nt = nL[g]; int *Lg = L[g]; int sw = 0; uint32_t oldbp = bpad[g]; int a = 0, c = 0, x;
		memcpy(tr, Lg, nt * sizeof(int));
		int mv = rnd() % 16;
		if (g > 0 && mv == 0) { bpad[g] = rnd() % 512; sw = 3; }
		else if (mv < 8 && nt > 1) { a = rnd() % nt; c = rnd() % nt; x = Lg[a]; Lg[a] = Lg[c]; Lg[c] = x; sw = 1; }
		else if (nt > 1)
		{	// move um trecho de 1..4 secoes para outro lugar
			int len = 1 + rnd() % 4; a = rnd() % nt; if (a + len > nt) len = nt - a; c = rnd() % (nt - len + 1);
			int tmp[4]; memcpy(tmp, &Lg[a], len * sizeof(int)); memmove(&Lg[a], &Lg[a + len], (nt - a - len) * sizeof(int)); memmove(&Lg[c + len], &Lg[c], (nt - len - c) * sizeof(int)); memcpy(&Lg[c], tmp, len * sizeof(int)); sw = 2;
		}
		else continue;
		for (int k = 0; k < nscn; k++) sc[k] = cmiss[k];
		layout(g); double v = total(g); it++;
		if (v <= cur || exp(-(v - cur) / T) > rndf())
		{
			cur = v; acc++;
			if (v < bestv) { bestv = v; for (uint32_t h = 0; h < NG; h++) { memcpy(bestL[h], L[h], nL[h] * sizeof(int)); bestbp[h] = bpad[h]; } }
		}
		else { memcpy(Lg, tr, nt * sizeof(int)); bpad[g] = oldbp; layout(g); for (int k = 0; k < nscn; k++) cmiss[k] = sc[k]; }
		(void)sw;
		if (it % 2000 == 0) { fprintf(stderr, "\rit %ld  atual %.4f melhor %.4f  T %.5f", it, cur, bestv, T); }
	}
	for (uint32_t g = 0; g < NG; g++) { memcpy(L[g], bestL[g], nL[g] * sizeof(int)); bpad[g] = bestbp[g]; memset(inL, 0, N); }
	for (uint32_t g = 0; g < NG; g++) for (int k = 0; k < nL[g]; k++) inL[L[g][k]] = 1;
	for (uint32_t g = 0; g < NG; g++) layout(g);
	double fin = total(-1);
	printf("\niteracoes %ld aceitas %ld  objetivo %.4f -> %.4f\n", it, acc, 1.0, fin);
	for (int k = 0; k < nscn; k++) printf("  %s natural %llu -> %llu (%.1f%%)\n", scn[k].name, (unsigned long long)scn[k].base_miss, (unsigned long long)cmiss[k], 100.0 * cmiss[k] / scn[k].base_miss);
	snprintf(p, sizeof p, "%s.best", argv[1]); f = fopen(p, "w");
	for (uint32_t g = 0; g < NG; g++) { if (g) fprintf(f, "base %u %u\n", g, bpad[g]); fprintf(f, "%u", g); for (int k = 0; k < nL[g]; k++) fprintf(f, " %d", L[g][k]); fprintf(f, "\n"); }
	fclose(f); return 0;
}
