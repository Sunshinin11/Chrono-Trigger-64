// interpretador do codigo original do PSX (R3000), com os mesmos servicos do HAL
#include <libdragon.h>
#include <setjmp.h>
#include "hal_native_rt.h"
#include "tab.inc"
int g_interp; extern int host_hal(uint32_t a), host_hal_de(uint32_t a,uint32_t de); static int depth; static struct{uint32_t a;ct_regs_t s;int d;}JB[16]; static jmp_buf D[64]; static uint32_t lzcs; uint32_t g_ipc; uint64_t g_ins;
#define r g_ct_regs.r
extern int g_trf; void tr_sai(uint32_t f);
static void run(uint32_t pc,uint32_t fim);
void interp_call(uint32_t a){ if(host_hal(a)){host_unres(a);return;} uint32_t s=r[31],f=0xBEE00000u+(++depth)*16; r[31]=f; run(a,f); if(g_trf&&g_vf==g_trf)tr_sai(a); depth--; r[31]=s; }
uint32_t g_rl0,g_rl1; static uint8_t rlog_ant[0x20000],rlog_n[0x20000]; static uint32_t rlog_pc[0x20000]; static void g_rlog(uint32_t a,uint32_t p){ a&=0x1FFFFF; if(a<0x10000||a>=0x30000)return; a-=0x10000; if(g_vf<5700)return; if(g_vf<g_rl0){if(!getenv("RLT"))rlog_ant[a]=1;} else if(g_vf<g_rl1){rlog_n[a]=1;rlog_pc[a]=p;} }
void rlog_fim(void){for(int i=0;i<0x20000;i++)if(rlog_n[i]&&!rlog_ant[i])fprintf(stderr,"lido so agora %08x pc %08x\n",0x80010000+i,rlog_pc[i]);}
extern int g_trf; void tr_sai(uint32_t f); static uint32_t pf[512],pr[512]; static int np;
static void run(uint32_t pc,uint32_t fim){ int vd=depth; volatile uint32_t vpc=pc; if(setjmp(D[depth])){ depth=vd; pc=r[31]; }
 uint32_t npc=pc+4; int chk=1,nchk=0,salto=0; g_ipc=0;
 for(;;){ 
  if(pc==fim)return;
  if(pc==0x80036288u)host_modo();
  if(chk&&(chk=0,host_hal_de(pc,g_ipc))){ uint32_t ra=r[31]; g_ipc=pc;
    if(pc==0x8004AAECu){ int k=0;for(int i=0;i<16;i++)if(JB[i].a==r[4]||!JB[i].a){k=i;break;} JB[k].a=r[4];JB[k].s=g_ct_regs;JB[k].d=depth;r[2]=0; }
    else if(pc==0x8004AAFCu){ int k=-1;for(int i=0;i<16;i++)if(JB[i].a==r[4])k=i; if(k<0){host_msg("longjmp sem setjmp");exit(3);} uint32_t v=r[5]?r[5]:1; int d=JB[k].d; g_ct_regs=JB[k].s; r[2]=v; if(d!=depth)longjmp(D[d],1); ra=r[31]; }
    else { int q=0; for(unsigned t=0;t<sizeof tb/sizeof tb[0];t++)if(tb[t].a==pc){tb[t].f();q=1;break;} if(!q)ct_native_call(pc); }
    pc=ra;npc=pc+4;continue; }
  if((pc&3)||(pc&0x1FFFFFFF)<0x10000||(pc&0x1FFFFFFF)>=0x200000){ host_msg("PC invalido %08x ra=%08x",pc,r[31]); exit(4); }
  if(g_trf&&g_vf==g_trf){ while(np&&pr[np-1]==pc){np--;tr_sai(pf[np]);} } /*tr_ret*/
  chk=salto; salto=nchk=0; g_ipc=pc; g_ins++; uint32_t i=*ct_rw(pc),cur=pc; pc=npc; npc+=4; uint32_t rs=i>>21&31,rt=i>>16&31,rd=i>>11&31,sh=i>>6&31; int32_t im=(int16_t)i; uint32_t a=r[rs]+im,x;
  #define AL(m) if(a&m){host_msg("acesso desalinhado %08x em %08x",a,cur);}
  #define BR(c) if(c)npc=cur+4+im*4
  if(g_trf&&g_vf==g_trf&&((i>>26)==3||((i>>26)==0&&(i&63)==9))&&np<512){pf[np]=(i>>26)==3?(cur&0xF0000000)|(i&0x3FFFFFF)<<2:r[rs];pr[np++]=cur+8;}
  {static int ct=-1; if(ct<0)ct=getenv("CALLT")?atoi(getenv("CALLT")):0; if(ct&&g_vf==ct&&((i>>26)==3||((i>>26)==0&&(i&63)==9)))fprintf(stderr,"C %08x %08x %x %x\n",(i>>26)==3?(cur&0xF0000000)|(i&0x3FFFFFF)<<2:r[rs],cur,r[4],r[5]);}
  if(g_rl1&&(i>>26)>=32&&(i>>26)<39)g_rlog(a,cur);
  switch(i>>26){
   case 0: switch(i&63){ case 0:x=r[rt]<<sh;break;case 2:x=r[rt]>>sh;break;case 3:x=(int32_t)r[rt]>>sh;break;case 4:x=r[rt]<<(r[rs]&31);break;case 6:x=r[rt]>>(r[rs]&31);break;case 7:x=(int32_t)r[rt]>>(r[rs]&31);break;
     case 8:npc=r[rs];salto=rs!=31;continue;case 9:x=cur+8;{uint32_t t=r[rs];if(rd)r[rd]=x;npc=t;salto=1;}continue; case 12:continue;case 13:host_msg("break em %08x",cur);continue;
     case 16:x=g_ct_regs.hi;break;case 17:g_ct_regs.hi=r[rs];continue;case 18:x=g_ct_regs.lo;break;case 19:g_ct_regs.lo=r[rs];continue;
     case 24:{int64_t p=(int64_t)(int32_t)r[rs]*(int32_t)r[rt];g_ct_regs.lo=p;g_ct_regs.hi=p>>32;continue;}case 25:{uint64_t p=(uint64_t)r[rs]*r[rt];g_ct_regs.lo=p;g_ct_regs.hi=p>>32;continue;}
     case 26:if(!r[rt]){host_msg("divisao por zero em %08x",cur);}else if(r[rt]==~0u){g_ct_regs.lo=-r[rs];g_ct_regs.hi=0;}else{g_ct_regs.lo=(int32_t)r[rs]/(int32_t)r[rt];g_ct_regs.hi=(int32_t)r[rs]%(int32_t)r[rt];}continue;
     case 27:if(!r[rt]){host_msg("divisao por zero em %08x",cur);}else{g_ct_regs.lo=r[rs]/r[rt];g_ct_regs.hi=r[rs]%r[rt];}continue;
     case 32:case 33:x=r[rs]+r[rt];break;case 34:case 35:x=r[rs]-r[rt];break;case 36:x=r[rs]&r[rt];break;case 37:x=r[rs]|r[rt];break;case 38:x=r[rs]^r[rt];break;case 39:x=~(r[rs]|r[rt]);break;case 42:x=(int32_t)r[rs]<(int32_t)r[rt];break;case 43:x=r[rs]<r[rt];break;
     default:host_msg("instrucao desconhecida %08x em %08x",i,cur);exit(5);} if(rd)r[rd]=x;continue;
   case 1:{int c=rt&1?(int32_t)r[rs]>=0:(int32_t)r[rs]<0; if(rt&16)r[31]=cur+8; BR(c);continue;}
   case 2:npc=(cur&0xF0000000)|(i&0x3FFFFFF)<<2;salto=1;continue;case 3:r[31]=cur+8;npc=(cur&0xF0000000)|(i&0x3FFFFFF)<<2;salto=1;continue;
   case 4:BR(r[rs]==r[rt]);continue;case 5:BR(r[rs]!=r[rt]);continue;case 6:BR((int32_t)r[rs]<=0);continue;case 7:BR((int32_t)r[rs]>0);continue;
   case 8:case 9:x=a;break;case 10:x=(int32_t)r[rs]<im;break;case 11:x=r[rs]<(uint32_t)im;break;case 12:x=r[rs]&(i&0xFFFF);break;case 13:x=r[rs]|(i&0xFFFF);break;case 14:x=r[rs]^(i&0xFFFF);break;case 15:x=i<<16;break;
   case 32:x=(int8_t)ct_rd8(a);break;case 33:AL(1);x=(int16_t)ct_rd16(a);break;case 34:x=ct_lwl(r[rt],a);break;case 35:AL(3);x=ct_rd32(a);break;case 36:x=ct_rd8(a);break;case 37:AL(1);x=ct_rd16(a);break;case 38:x=ct_lwr(r[rt],a);break;
   case 40:ct_wr8(a,r[rt]);continue;case 41:AL(1);ct_wr16(a,r[rt]);continue;case 42:ct_swl(a,r[rt]);continue;case 43:AL(3);ct_wr32(a,r[rt]);continue;case 46:ct_swr(a,r[rt]);continue;
   case 18: if(rs==4){if(rd==30)lzcs=r[rt];continue;} if(rs==0&&rd==31){uint32_t z=lzcs;if(z>>31)z=~z;x=z?__builtin_clz(z):32;break;} 
   default:host_msg("instrucao desconhecida %08x em %08x",i,cur);exit(5); }
  if(rt)r[rt]=x; } }
