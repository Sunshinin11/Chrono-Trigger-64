// SPU do PSX (modelo de referencia) para o verificador
#include <libdragon.h>
#include <math.h>
#include "hal_native_rt.h"
static uint8_t ram[0x80000]; static uint16_t reg[256]; static int16_t rv[0x40000];
typedef struct{int on,ph,lv,cnt;uint32_t ad,rep,pc;int h1,h2;int16_t b[31];int fl;}V; static V v[24]; static uint32_t endx,taddr,madr,bcr,chcr,dpcr,dicr;
FILE *g_wav,*g_spulog; uint64_t g_smp; extern uint32_t g_vf;
static const int F0[5]={0,60,115,98,122},F1[5]={0,0,-52,-55,-60};
static int cl(int x){return x>32767?32767:x<-32768?-32768:x;}
static void dec(V*o){ uint8_t*p=ram+(o->ad&0x7FFF0); int s=p[0]&15,f=(p[0]>>4)&7; if(s>12)s=9; if(f>4)f=4; o->b[0]=o->b[28];o->b[1]=o->b[29];o->b[2]=o->b[30];
  if(p[1]&4)o->rep=o->ad; for(int i=0;i<28;i++){int n=(p[2+i/2]>>((i&1)*4))&15; int x=((int16_t)(n<<12))>>s; x+=(F0[f]*o->h1+F1[f]*o->h2+32)>>6; x=cl(x);o->h2=o->h1;o->h1=x;o->b[3+i]=x;} o->fl=p[1];}
static void env(V*o,uint16_t a1,uint16_t a2){ int ex,sh,st,inc; switch(o->ph){case 0:ex=a1>>15;sh=(a1>>10)&31;st=7-((a1>>8)&3);inc=1;break;case 1:ex=1;sh=(a1>>4)&15;st=-8;inc=0;break;
  case 2:ex=a2>>15;inc=!((a2>>14)&1);sh=(a2>>8)&31;st=inc?7-((a2>>6)&3):-8+((a2>>6)&3);break;default:ex=(a2>>5)&1;sh=a2&31;st=-8;inc=0;}
  int cy=1<<(sh>11?sh-11:0); int d=st*(1<<(sh<11?11-sh:0)); if(ex&&inc&&o->lv>0x6000)cy*=4; if(++o->cnt<cy)return; o->cnt=0; if(ex&&!inc)d=(d*o->lv)>>15; o->lv+=d; if(o->lv<0)o->lv=0; if(o->lv>32767)o->lv=32767;
  if(o->ph==0&&o->lv>=32767)o->ph=1; else if(o->ph==1&&o->lv<=(((a1&15)+1)<<11))o->ph=2; else if(o->ph==3&&!o->lv)o->on=0;}
#define R(o) ((int16_t)reg[(o)/2])
static uint32_t rb; static uint32_t rad(int o){uint32_t s=reg[0x1A2/2]*4u,n=0x40000-s,a=rb+o; return s+((a-s)%n+n)%n;}
static int rvr(int base,int o){return rv[rad(base+o)&0x3FFFF];} static void rvw(int base,int o,int x){rv[rad(base+o)&0x3FFFF]=cl(x);}
#define A(i) (reg[(0x1C0+2*(i))/2]*4)
#define C(i) R(0x1C0+2*(i))
static void kon(uint32_t m,int b){for(int i=0;i<16;i++)if(m>>i&1&&i+b<24){V*w=&v[i+b];memset(w,0,sizeof*w);w->on=1;w->ad=reg[((i+b)*16+6)/2]*8u;w->rep=w->ad;endx&=~(1u<<(i+b));dec(w);w->pc=3<<12;}}
static void koff(uint32_t m,int b){for(int i=0;i<16;i++)if(m>>i&1&&i+b<24&&v[i+b].on){v[i+b].ph=3;v[i+b].cnt=0;}}
void spu_step(int N){ static int nt,rol,ror_,il,ir,par; static uint32_t lfsr=1; static double pl,pr;
  for(int s=0;s<N;s++,g_smp++){ int cnt=reg[0x1AA/2]; int st=((cnt>>8)&3)+4,sh=(cnt>>10)&15; nt-=st; if(nt<0){int p=((lfsr>>15)^(lfsr>>12)^(lfsr>>11)^(lfsr>>10)^1)&1; lfsr=(lfsr<<1|p)&0xFFFF; nt+=0x20000>>sh; if(nt<0)nt+=0x20000>>sh;}
    uint32_t nm=reg[0x194/2]|reg[0x196/2]<<16, em=reg[0x198/2]|reg[0x19A/2]<<16; double l=0,r=0,el=0,er=0;
    for(int q=0;q<24;q++){V*w=&v[q]; if(!w->on)continue; uint16_t*g=&reg[q*8]; int x; int ip=w->pc>>12; double fr=(w->pc&4095)/4096.0;
      if(nm>>q&1)x=(int16_t)lfsr; else { double u=1-fr; int16_t*b=w->b+(ip<3?0:ip-3); x=(int)((b[0]*(u*u*u/6)+b[1]*(2/3.-fr*fr+fr*fr*fr/2)+b[2]*(2/3.-u*u+u*u*u/2)+b[3]*(fr*fr*fr/6))*0.995);}
      env(w,g[4],g[5]); double y=x*(double)w->lv/32768; double vl=(int16_t)(g[0]<<1)/32768.0,vr=(int16_t)(g[1]<<1)/32768.0; if(g[0]&0x8000)vl=(g[0]&0x7f)/127.0; if(g[1]&0x8000)vr=(g[1]&0x7f)/127.0;
      l+=y*vl;r+=y*vr; if(em>>q&1){el+=y*vl;er+=y*vr;}
      int p=g[2]; if(p>0x3FFF)p=0x4000; w->pc+=p; while((w->pc>>12)>=31){ w->pc-=28<<12; if(w->fl&1){endx|=1u<<q;w->ad=w->rep; if(!(w->fl&2)){w->on=0;w->lv=0;}} else w->ad+=16; if(w->on)dec(w);} }
    l=cl(l);r=cl(r); il+=cl(el);ir+=cl(er);
    if((par^=1)==0){ int Li=cl(il/2),Ri=cl(ir/2); il=ir=0; if(cnt&0x80){
      #define M(x,y) ((int)(((int64_t)(x)*(y))>>15))
      int dA1=A(0),dA2=A(1),iir=C(2),c1=C(3),c2=C(4),c3=C(5),c4=C(6),wall=C(7),ap1=C(8),ap2=C(9); int Ls=M(Li,C(30)),Rs=M(Ri,C(31));
      #define IIR(m,d,in) {int q=rvr(A(m),-1); rvw(A(m),0,cl(M(cl(in+M(rvr(A(d),0),wall))-q,iir)+q));}
      IIR(10,16,Ls) IIR(11,17,Rs) IIR(18,25,Ls) IIR(19,24,Rs)
      int lo=cl(M(rvr(A(12),0),c1)+M(rvr(A(14),0),c2)+M(rvr(A(20),0),c3)+M(rvr(A(22),0),c4)), ro=cl(M(rvr(A(13),0),c1)+M(rvr(A(15),0),c2)+M(rvr(A(21),0),c3)+M(rvr(A(23),0),c4)), z;
      z=rvr(A(26),-dA1); lo=cl(lo-M(z,ap1)); rvw(A(26),0,lo); lo=cl(M(lo,ap1)+z); z=rvr(A(27),-dA1); ro=cl(ro-M(z,ap1)); rvw(A(27),0,ro); ro=cl(M(ro,ap1)+z);
      z=rvr(A(28),-dA2); lo=cl(lo-M(z,ap2)); rvw(A(28),0,lo); lo=cl(M(lo,ap2)+z); z=rvr(A(29),-dA2); ro=cl(ro-M(z,ap2)); rvw(A(29),0,ro); ro=cl(M(ro,ap2)+z);
      rol=lo;ror_=ro; if(++rb>=0x40000)rb=reg[0x1A2/2]*4u; } else rol=ror_=0; }
    if(g_wav){ double ml=R(0x180)*2/32768.0,mr=R(0x182)*2/32768.0; if(!(cnt&0x4000))ml=mr=0; pl+=(rol-pl)*.6; pr+=(ror_-pr)*.6;
      int16_t O[2]={cl(l*ml+pl*R(0x184)/32768.0),cl(r*mr+pr*R(0x186)/32768.0)}; fwrite(O,2,2,g_wav);} } }
static uint32_t rd16(uint32_t a){ if(a<0x1F801C00u||a>=0x1F801E00u)return 0; uint32_t o=a-0x1F801C00u; if(o==0x1AE)return reg[0x1AA/2]&0x3F; if(o==0x19C)return endx&0xFFFF; if(o==0x19E)return endx>>16&0xFF;
  if(o<0x180&&(o&15)==12)return v[o>>4].lv; return reg[o/2]; }
static void wr16(uint32_t a,uint16_t x){ if(a<0x1F801C00u||a>=0x1F801E00u)return; uint32_t o=a-0x1F801C00u; reg[o/2]=x; if(g_spulog)fprintf(g_spulog,"%u %03x %04x\n",g_vf,o,x);
  switch(o){case 0x1A2:rb=x*4u;break;case 0x1A6:taddr=x*8u&0x7FFFF;break;case 0x1A8:ram[taddr]=x;ram[taddr+1&0x7FFFF]=x>>8;taddr=taddr+2&0x7FFFF;break;case 0x188:kon(x,0);break;case 0x18A:kon(x,16);break;case 0x18C:koff(x,0);break;case 0x18E:koff(x,16);break;} }
static void dma(void){ uint32_t w=(bcr&0xFFFF)*(bcr>>16); if(!(bcr>>16))w=bcr&0xFFFF; for(uint32_t i=0;i<w*4;i++){ uint32_t a=taddr+i&0x7FFFF; if(chcr&1)ram[a]=*ct_rb(madr+i); else *ct_rb(madr+i)=ram[a]; } taddr=taddr+w*4&0x7FFFF; reg[0x1A6/2]=taddr>>3; }
uint32_t ct_io_rd(uint32_t a,int n){ if(a>=0x1F8010C0u&&a<0x1F8010D0u)switch(a&12){case 0:return madr;case 4:return bcr;case 8:return chcr&~0x01000000u;} if(a==0x1F8010F0u)return dpcr; if(a==0x1F8010F4u)return dicr; host_io(a,0);
  if(n==4)return rd16(a)|rd16(a+2)<<16; if(n==1){uint32_t w=rd16(a&~1u);return a&1?w>>8:w&255;} return rd16(a);}
void ct_io_wr(uint32_t a,uint32_t x,int n){ if(a>=0x1F8010C0u&&a<0x1F8010D0u){switch(a&12){case 0:madr=x&0x1FFFFF;break;case 4:bcr=x;break;case 8:chcr=x;if(x&0x01000000u)dma();}return;} if(a==0x1F8010F0u){dpcr=x;return;} if(a==0x1F8010F4u){dicr=x;return;} host_io(a,1);
  if(n==4){wr16(a,x);wr16(a+2,x>>16);return;} if(n==2){wr16(a,x);return;} uint32_t o=a&~1u,w=rd16(o); wr16(o,a&1?(w&255)|x<<8:(w&0xFF00)|(x&255)); }
void ct_spu_init(void){} void ct_spu_submit(void){} void ct_spu_silence(void){for(int i=0;i<24;i++)v[i].on=0;} void ct_spu_resume(void){}

void ct_spu_tick(void){}
