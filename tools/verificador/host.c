// verificador do Chrono Trigger 64: roda o codigo convertido e o original (interpretado) lado a lado e compara a memoria a cada quadro
#define _GNU_SOURCE
#include <libdragon.h>
#include <stdarg.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <execinfo.h>
#include <ucontext.h>
#include <sched.h>
#include <sys/prctl.h>
#include "hal_native_rt.h"
#include "hal.h"
extern uint32_t g_rl0,g_rl1; void rlog_fim(void); uint32_t g_vf; int g_desenha,g_verb; static const char*quem="?"; extern uint32_t g_ipc; extern uint64_t g_ins; extern FILE*g_wav,*g_spulog; extern uint16_t vram[512][1024]; extern int env_r[4]; extern uint32_t s_heap_ptr; static int lin; static struct { volatile uint32_t v[2]; volatile int morto[2]; volatile uint32_t ok; volatile int dif; } *S; static int eu;
static struct { volatile uint32_t v[2]; volatile int morto[2]; volatile uint32_t ok; volatile int dif; } *S_; static uint8_t *M[2],*Q[2]; static int par=0;
static int nmsg; void host_msg(const char*f,...){ if(nmsg++>60)return; va_list a;va_start(a,f);fprintf(stderr,"[%s f=%u modo=%u mapa=%03x pc=%08x] ",quem,g_vf,ct_rd32(0x8006255Cu),ct_rd16(0x8002E100u),g_ipc);vfprintf(stderr,f,a);fputc('\n',stderr);va_end(a); }
void debugf(const char*f,...){ if(g_verb!=1)return; va_list a;va_start(a,f);vfprintf(stderr,f,a);va_end(a); }
void host_unres(uint32_t a){ static uint32_t t[64];static int n; for(int i=0;i<n;i++)if(t[i]==a)return; if(n<64)t[n++]=a; host_msg("funcao inexistente %08x ra=%08x",a,g_ct_regs.r[31]); }
void host_io(uint32_t a,int w){ if((a>=0x1F801000u&&a<0x1F803000u))return; static uint32_t t[64];static int n; uint32_t k=g_interp?g_ipc:a>>8; for(int i=0;i<n;i++)if(t[i]==k)return; if(n<64)t[n++]=k; host_msg("%s endereco invalido %08x ra=%08x",w?"escrita em":"leitura de",a,g_ct_regs.r[31]); }
// arquivos
static struct{FILE*f;int n;}F[32]; int dfs_open(const char*p){ char b[300]; snprintf(b,300,"%s/build/fs2%s",getenv("CT_RAIZ")?getenv("CT_RAIZ"):"../..",p); FILE*f=fopen(b,"rb"); if(!f){if(!strstr(p,".pak"))host_msg("arquivo ausente %s",p);return -1;} for(int i=1;i<32;i++)if(!F[i].f){F[i].f=f;fseek(f,0,2);F[i].n=ftell(f);rewind(f);return i;} abort(); }
int dfs_read(void*d,int s,int n,int h){return fread(d,1,s*n,F[h].f);} int dfs_seek(int h,int o,int w){return fseek(F[h].f,o,w);} int dfs_size(int h){return F[h].n;} int dfs_close(int h){fclose(F[h].f);F[h].f=0;return 0;}
static uint8_t sram[0x8000]; int sram_detect(void){return 1;} void sram_read(void*d,uint32_t o,int n){memcpy(d,sram+o,n);} void sram_write(const void*s,uint32_t o,int n){memcpy(sram+o,s,n);}
uint64_t get_ticks_us(void){return 1000000+g_vf*16667ull;} uint64_t get_ticks_ms(void){return get_ticks_us()/1000;} uint32_t TICKS_READ(void){return get_ticks_us()*47;}
static void(*vih)(void); void register_VI_handler(void(*f)(void)){vih=f;} void ct_spu_update(void){if(vih)vih();} uint32_t ct_akao_ticks_due(void){return 1;}
#include "ovl.inc"
#include "halset.inc"
/* servicos de calculo que o HAL reescreveu: no lado original roda a rotina do proprio jogo, para conferir a reescrita */
static const uint32_t puro[]={0x8004ABACu,0x8004703C,0x80055F0C,0x80055F4C,0x800561AC,0x80055EAC,0x80055FDC,0x80055E6C,0x80055EEC,0x8005600C,0x8005605C,0x8005607C,0x800560BC,0x800560DC,0x800561DC,0x8005611C,0x80055F8C,0x80055FBC,0x80056F5C,0x80055C4C};
static int epuro(uint32_t a){for(unsigned i=0;i<sizeof puro/4;i++)if(puro[i]==a)return 1;return 0;}
int host_hal(uint32_t a){ if(epuro(a))return 0; for(unsigned i=0;i<sizeof hx/4;i++)if(hx[i]==a)return 1; if(a>=0x8004AADCu&&a<0x8005B000u){ for(unsigned i=0;i<sizeof lx/4;i++)if(lx[i]==a)return 0; return 1; } return a==0x800A0C50u&&g_ct_pending_ovl==CT_OVL_MOVIE; }
int host_hal_de(uint32_t a,uint32_t de){ if(epuro(a))return 0; if(a==0x800562F0u||a==0x80057088u)return 0; if(a<0x8003B000u||a>=0x8005B000u)return a==0x800A0C50u&&host_hal(a); if(a<0x8004AADCu)return host_hal(a); if(de>=0x8004AADCu&&de<0x8005B000u){ /* dentro de funcao erguida: so alvo exato */ for(unsigned i=0;i<sizeof hx/4;i++)if(hx[i]==a)return 1; if((*ct_rw(de-4)>>26)==3)return host_hal(a); return 0; } return host_hal(a); }
void ct_fmv_play(uint32_t id){ host_msg("filme %u",id); }
// controle: roteiro e/ou sorteio
static const char*rot; static uint32_t semente; static int rnd_de=1<<30; static uint32_t cur_pad;
static uint32_t bt(char c){switch(c){case'U':return PSX_PAD_UP;case'D':return PSX_PAD_DOWN;case'L':return PSX_PAD_LEFT;case'R':return PSX_PAD_RIGHT;case'A':case'X':return PSX_PAD_CROSS;case'B':case'O':return PSX_PAD_CIRCLE;case'T':return PSX_PAD_TRIANGLE;case'Q':return PSX_PAD_SQUARE;case'S':return PSX_PAD_START;case'E':return PSX_PAD_SELECT;case'1':return PSX_PAD_L1;case'2':return PSX_PAD_R1;}return 0;}
void joypad_poll(void){} joypad_inputs_t joypad_get_inputs(int p){joypad_inputs_t j={0};return j;} static uint32_t ult_pad; static int parado; uint32_t __wrap_hal_pad_read(int p){ult_pad=g_vf;parado=0;return cur_pad;}
static uint32_t xr(void){semente^=semente<<13;semente^=semente>>17;semente^=semente<<5;return semente;}
typedef struct{uint32_t f,m;}PD; static PD pd[4096]; static int npd; typedef struct{uint32_t f;char c;uint32_t a,v;char n[128];}EV; static EV ev[1024]; static int nev;
static uint32_t fim=600; static int salva_cada=0; static const char*dir=".";
static uint16_t cp[512][512]; static void ppm(const char*n){ FILE*f=fopen(n,"wb"); if(!f)return; int x=env_r[0],y=env_r[1],w=env_r[2],h=env_r[3]; fprintf(f,"P6\n%d %d\n255\n",w,h); for(int j=0;j<h;j++)for(int i=0;i<w;i++){uint16_t c=w>=1024?vram[y+j&511][x+i&1023]:cp[j][i];uint8_t q[3]={(c&31)<<3,(c>>5&31)<<3,(c>>10&31)<<3};fwrite(q,1,3,f);} fclose(f); }
static int quer,desenhou; static uint16_t cp[512][512]; void host_quadro(void){ desenhou=1; if(g_desenha)for(int j=0;j<env_r[3]&&j<512;j++)memcpy(cp[j],&vram[env_r[1]+j&511][env_r[0]&1023],env_r[2]>512?1024:env_r[2]*2); }
static void foto(void){ if(!g_desenha)return; if(salva_cada&&g_vf%salva_cada==0)quer=1; if(desenhou&&quer){ char b[300]; snprintf(b,300,"%s/%s_%06u.ppm",dir,quem,g_vf); ppm(b); quer=0; } desenhou=0; }
static uint32_t modo_f=~0u,modo_v; void host_modo(void){ if(g_vf>=modo_f){ct_wr32_slow(0x8006255Cu,modo_v);host_msg("modo forcado %u",modo_v);modo_f=~0u;} }
static int ignora(uint32_t a){ return a>=0x1F0000u&&a<0x200000u; }
static uint32_t pilha=0x1F0000;
int g_trf; static FILE*trl; __attribute__((no_instrument_function)) void tr_sai(uint32_t f){ if(!trl){char b[99];snprintf(b,99,"t/tr.%c",g_interp?'o':'n');trl=fopen(b,"w");}
  uint64_t h=0; const uint64_t*p=(void*)0x80010000u,*e=(void*)0x801F0000u; for(;p<e;p++){ if(((uintptr_t)p&~7)==0x80062600)continue; h=(h^*p)*0x9E3779B97F4A7C15ull; h^=h>>29; } fprintf(trl,"%08x %016llx\n",f,(unsigned long long)h); fflush(trl); }
#include <dlfcn.h>
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void*f,void*c){} __attribute__((no_instrument_function)) void __cyg_profile_func_exit(void*f,void*c){ if(!g_trf||g_vf!=g_trf)return; Dl_info d; if(dladdr(f,&d)&&d.dli_sname){const char*q=strstr(d.dli_sname,"_fn_"); if(q)tr_sai(strtoul(q+4,0,16));} }
static uint8_t visto[0x80000]; static int nvisto; int maxdif=200;
static void compara(void){ int n=0;
  for(uint32_t p=0x10000;p<0x200000;p+=4096){ if(!memcmp(M[0]+p,M[1]+p,4096))continue;
    for(uint32_t a=p;a<p+4096;a+=4){ uint32_t x=*(uint32_t*)(M[0]+a),y=*(uint32_t*)(M[1]+a); if(x==y||visto[a>>2]||ignora(a)||(y>>20)==0xBEE)continue; visto[a>>2]=1; nvisto++; if(n++<12)fprintf(stderr,"[%s]  DIF f=%u %08x: convertido %08x original %08x\n",quem,g_vf,0x80000000u+a,x,y); } }
  static uint8_t vs[256]; for(int a=0;a<0x400;a+=4){uint32_t x=*(uint32_t*)(Q[0]+a),y=*(uint32_t*)(Q[1]+a); if(x!=y&&!vs[a/4]&&!(a>=0x300&&0)){vs[a/4]=1; if(g_verb>1)fprintf(stderr,"  rascunho f=%u %08x: %08x %08x\n",g_vf,0x1F800000u+a,x,y);} }
  if(n){ fprintf(stderr,"[%s] DIVERGIU f=%u modo=%u mapa=%03x: %d palavras novas\n",quem,g_vf,ct_rd32(0x8006255Cu),ct_rd16(0x8002E100u),n); if(nvisto>maxdif)S->dif=9; } }
static void grava(const char*n){ FILE*f=fopen(n,"wb"); fwrite((void*)0x80000000u,1,0x200000,f); fclose(f); }
static void lote(void); static uint32_t ck;
uint32_t hal_vsync(int mode){ g_ct.vblank_count++; spu_step(735);
  g_vf++; alarm(g_interp?25:10);
  foto(); if(g_vf-ult_pad>400&&!parado){parado=1;host_msg("PARADO: jogo sem ler o controle ha 400 quadros ra=%08x",g_ct_regs.r[31]); if(lin>=0){S->morto[eu]=1;_exit(6);} }
  if(par){ S->v[eu]=g_vf; while(S->v[!eu]<g_vf){ if(S->morto[!eu]){fprintf(stderr,"[%s] o outro lado parou em f=%u\n",quem,g_vf);_exit(7);} if(S->dif>3)_exit(9); sched_yield(); } if(eu==0){compara(); S->ok=g_vf;} else while(S->ok<g_vf){ if(S->morto[!eu])break; sched_yield(); } if(S->dif>3)_exit(9); }
  if(ck&&g_vf==ck)lote();
  for(int i=0;i<nev;i++)if(ev[i].f==g_vf)switch(ev[i].c){case'b':ct_wr8_slow(ev[i].a,ev[i].v);break;case'h':ct_wr16_slow(ev[i].a,ev[i].v);break;case'w':ct_wr32_slow(ev[i].a,ev[i].v);break;case'F':for(uint32_t q=0;q<ev[i].v>>8;q++)ct_wr8_slow(ev[i].a+q,ev[i].v);break;case'M':modo_f=g_vf;modo_v=ev[i].v?ev[i].v:ev[i].a;break;case'i':{char b[300];snprintf(b,300,"%s/%s",dir,ev[i].n);ppm(b);}break;case'v':{int k[4];memcpy(k,env_r,16);env_r[0]=env_r[1]=0;env_r[2]=1024;env_r[3]=512;char b[300];snprintf(b,300,"%s/%s",dir,ev[i].n);ppm(b);memcpy(env_r,k,16);fprintf(stderr,"env %d %d %d %d\n",k[0],k[1],k[2],k[3]);}break;case'g':if(eu==0){char b[300];snprintf(b,300,"%s/%s",dir,ev[i].n);grava(b);}break;}
  cur_pad=0; for(int i=0;i<npd;i++)if(g_vf>=pd[i].f&&g_vf<pd[i].f+(pd[i].m>>24?pd[i].m>>24:6))cur_pad|=pd[i].m&0xFFFF;
  if((int)g_vf>=rnd_de){ static uint32_t p,ate; if(g_vf>=ate){ uint32_t q=xr()%100; static const char d[]="UDLR"; p=0; if(q<45){p=bt(d[xr()&3]);ate=g_vf+8+xr()%50;} else if(q<80){p=bt('A');ate=g_vf+4;} else if(q<88){p=bt('B');ate=g_vf+4;} else if(q<91){p=bt("TQSE12"[xr()%6]);ate=g_vf+4;} else ate=g_vf+6; } cur_pad|=p; if(p&&!(p&0xF000)&&g_vf+1>=ate)cur_pad&=~p; }
  if(g_rl1&&g_vf>=g_rl1){rlog_fim();_exit(0);}
  if(g_vf>=fim){ if(eu==0||!par)fprintf(stderr,"[%s] fim f=%u modo=%u mapa=%03x instrucoes=%llu\n",quem,g_vf,ct_rd32(0x8006255Cu),ct_rd16(0x8002E100u),(unsigned long long)g_ins); if(g_wav)fclose(g_wav); if(g_spulog)fclose(g_spulog); _exit(0); }
  return g_ct.vblank_count; }
static void seg(int s,siginfo_t*i,void*u){ ucontext_t*c=u; if(s==SIGALRM){fprintf(stderr,"[%s] TRAVOU f=%u pc=%08x ra=%08x\n",quem,g_vf,g_ipc,g_ct_regs.r[31]);} else fprintf(stderr,"[%s] QUEBROU sinal %d f=%u modo=%u mapa=%03x endereco %p\n",quem,s,g_vf,ct_rd32(0x8006255Cu),ct_rd16(0x8002E100u),i->si_addr); if(!g_interp){void*b[24];int n=backtrace(b,24);backtrace_symbols_fd(b,n,2);} if(S)S->morto[eu]=1; _exit(8); }
static void mapa(int k){ int rm=syscall(319,"r",0),sm=syscall(319,"s",0); ftruncate(rm,0x200000);ftruncate(sm,0x1000);
  M[k]=mmap(0,0x200000,3,MAP_SHARED,rm,0);Q[k]=mmap(0,4096,3,MAP_SHARED,sm,0); static int fr[2],fs[2]; fr[k]=rm;fs[k]=sm; extern int g_fr[2],g_fs[2]; g_fr[k]=rm;g_fs[k]=sm; }
int g_fr[2],g_fs[2];
static void liga(int k){ if(mmap((void*)0x80000000ul,0x200000,3,MAP_SHARED|MAP_FIXED,g_fr[k],0)==MAP_FAILED)perror("ram"); if(mmap((void*)0xA0000000ul,0x200000,3,MAP_SHARED|MAP_FIXED,g_fr[k],0)==MAP_FAILED)perror("ram2"); if(mmap((void*)0x1F800000ul,0x1000,3,MAP_SHARED|MAP_FIXED,g_fs[k],0)==MAP_FAILED)perror("scr"); if(mmap((void*)0x9F800000ul,0x1000,3,MAP_SHARED|MAP_FIXED,g_fs[k],0)==MAP_FAILED)perror("scr2");
  if(mmap(0,0x200000,3,MAP_SHARED|MAP_FIXED,g_fr[k],0)==MAP_FAILED){ if(mmap((void*)0x10000ul,0x1F0000,3,MAP_SHARED|MAP_FIXED,g_fr[k],0x10000)==MAP_FAILED)perror("kuseg"); } }
static const char*wav,*lg; static int lin=-1;
#define W 2
typedef struct { volatile uint32_t v[2]; volatile int morto[2]; volatile uint32_t ok; volatile int dif; } SL;
static struct { volatile uint32_t seq,fimq[2]; volatile int n; int id[W]; char l[W][4096]; } *Z; static SL *slS[W]; static int slr[W][2],sls[W][2];
static void arg(char*a)  { if(!strncmp(a,"tr=",3))g_trf=atoi(a+3); else if(!strncmp(a,"ck=",3))ck=atoi(a+3); else if(!strncmp(a,"fim=",4))fim=atoi(a+4); else if(!strncmp(a,"wav=",4))wav=a+4; else if(!strncmp(a,"log=",4))lg=a+4; else if(!strncmp(a,"r:",2)){semente=atoi(a+2)*2654435761u+1;rnd_de=atoi(strrchr(a,':')+1);} else if(!strncmp(a,"d:",2))dir=a+2; else if(!strncmp(a,"rl=",3))sscanf(a+3,"%u,%u",&g_rl0,&g_rl1); else if(a[0]=='V')g_verb=1; else if(a[0]=='v')g_verb=2; else if(!strncmp(a,"max=",4))maxdif=atoi(a+4); else if(a[0]=='D'){g_desenha=1;salva_cada=atoi(a+1);} else if(!strncmp(a,"sram=",5)){FILE*f=fopen(a+5,"rb");if(f){fread(sram,1,sizeof sram,f);fclose(f);}}
    else { char*q=strchr(a,':'); uint32_t f=atoi(a); if(!q)return; char k=q[1]; q=strchr(q+1,':'); if(k=='p'){uint32_t b=0;for(q++;*q&&*q!=':';q++)b|=bt(*q); if(*q==':')b|=(uint32_t)atoi(q+1)<<24; pd[npd++]=(PD){f,b};} else {EV*e=&ev[nev++]; e->f=f;e->c=k; if(k=='i'||k=='g'||k=='v'){strcpy(e->n,q+1);g_desenha=1;} else{e->a=strtoul(q+1,&q,16);e->v=strtoul(q+1,0,16);}} } }
static int num; static void lote(void){ ck=0; alarm(0); uint32_t sq=0; fflush(stderr); for(;;){ sq++;
    if(eu==0){ int n=0; for(;n<W;n++){ if(!fgets(Z->l[n],4096,stdin))break; Z->id[n]=num++; memset(slS[n],0,sizeof(SL)); } Z->n=n; Z->seq=sq; } else while(Z->seq<sq)usleep(200);
    int n=Z->n; pid_t p[W]; for(int k=0;k<n;k++){ p[k]=fork(); if(p[k]==0){ prctl(1,9); uint8_t*x=mmap(0,0x200000,3,MAP_SHARED,slr[k][eu],0),*y=mmap(0,4096,3,MAP_SHARED,sls[k][eu],0); memcpy(x,M[eu],0x200000);memcpy(y,Q[eu],4096); g_fr[eu]=slr[k][eu];g_fs[eu]=sls[k][eu]; liga(eu);
        for(int j=0;j<2;j++){M[j]=mmap(0,0x200000,3,MAP_SHARED,slr[k][j],0);Q[j]=mmap(0,4096,3,MAP_SHARED,sls[k][j],0);} S=(void*)slS[k]; S->v[eu]=g_vf; lin=Z->id[k]; static char nm[64]; snprintf(nm,64,"%d %s",lin,quem); quem=nm; nvisto=0; nmsg=0;
        static char cpl[4096]; memcpy(cpl,Z->l[k],4096); char*q=strtok(cpl," \n"),*L[1024]; int nl=0; while(q&&nl<1024){L[nl++]=strdup(q);q=strtok(0," \n");} usleep(eu?0:3000); for(int j=0;j<nl;j++)arg(L[j]); return; } }
    for(int k=0;k<n;k++){int st;waitpid(p[k],&st,0); if(eu==0||!par){ if(WIFEXITED(st)&&WEXITSTATUS(st)==0)continue; fprintf(stderr,"[%d] terminou com %d\n",Z->id[k],WIFEXITED(st)?WEXITSTATUS(st):-WTERMSIG(st)); } else if(WIFEXITED(st)&&WEXITSTATUS(st))fprintf(stderr,"[%d] original terminou com %d\n",Z->id[k],WEXITSTATUS(st)); }
    Z->fimq[eu]=sq; if(par)while(Z->fimq[!eu]<sq)usleep(200); if(n<W)_exit(0); } }
int main(int c,char**v){ { extern unsigned char ct_lang; if(getenv("CT_LANG")) ct_lang=atoi(getenv("CT_LANG")); }  // ct modo(n|o|p) fim [eventos: f:p:botoes[:dur] f:b|h|w:ender:valor f:i:arq f:g:arq r:semente:de d:dir D[n] V wav=arq log=arq load=...]
  int m=c>1?v[1][0]:'n'; if(c>2)fim=atoi(v[2]); 
  for(int i=3;i<c;i++)arg(v[i]);
  Z=mmap(0,sizeof *Z,3,MAP_SHARED|MAP_ANONYMOUS,-1,0); for(int k=0;k<W;k++){slS[k]=mmap(0,4096,3,MAP_SHARED|MAP_ANONYMOUS,-1,0);for(int j=0;j<2;j++){slr[k][j]=syscall(319,"r",0);sls[k][j]=syscall(319,"s",0);ftruncate(slr[k][j],0x200000);ftruncate(sls[k][j],4096);}}
  S=mmap(0,4096,3,MAP_SHARED|MAP_ANONYMOUS,-1,0); mapa(0); if(m=='p'){mapa(1);par=1; if(fork()==0){eu=1;prctl(1,9);}} g_interp=m=='o'||eu==1; quem=g_interp?"original":"convertido"; liga(eu);
  stack_t ss={malloc(1<<20),0,1<<20}; sigaltstack(&ss,0); struct sigaction sa={0}; sa.sa_sigaction=seg; sa.sa_flags=SA_SIGINFO|SA_ONSTACK; int sg[]={SIGSEGV,SIGBUS,SIGFPE,SIGILL,SIGABRT,SIGALRM}; for(int i=0;i<6;i++)sigaction(sg[i],&sa,0);
  if(wav&&!eu||wav&&!par){g_wav=fopen(wav,"wb");} if(lg){char b[300];snprintf(b,300,"%s.%c",lg,g_interp?'o':'n');g_spulog=fopen(b,"w");}
  ct_native_boot_kok_field(); host_msg("programa terminou"); if(S)S->morto[eu]=1; return 0; }
