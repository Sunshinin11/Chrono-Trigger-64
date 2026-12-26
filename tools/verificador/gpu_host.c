// GPU do PSX por software (referencia de imagem)
#include <libdragon.h>
#include "hal_native_rt.h"
#include "hal.h"
hal_diag_t g_hal_diag; uint16_t vram[512][1024]; static int cx0,cy0,cx1=1023,cy1=511,ox,oy; static uint16_t tpg; static int twmx,twmy,twox,twoy,stp,chk; int env_r[4]={0,0,320,240};
static inline int s11(uint32_t v){return (int32_t)(v<<21)>>21;}
static inline void px(int x,int y,uint16_t c,int semi,int abr){ if(x<cx0||x>cx1||y<cy0||y>cy1)return; uint16_t*d=&vram[y&511][x&1023]; if(chk&&*d&0x8000)return;
  if(semi){int r=0; for(int s=0;s<15;s+=5){int b=*d>>s&31,f=c>>s&31,q; switch(abr){case 0:q=(b+f)>>1;break;case 1:q=b+f;break;case 2:q=b-f;break;default:q=b+(f>>2);} q=q<0?0:q>31?31:q; r|=q<<s;} c=r|(c&0x8000);} *d=c|(stp?0x8000:0); }
static inline uint16_t tex(int u,int v,int cl){ u=(u&~(twmx*8))|((twox&twmx)*8); v=(v&~(twmy*8))|((twoy&twmy)*8); u&=255;v&=255; int bx=(tpg&15)*64,by=(tpg&16)*16; int m=tpg>>7&3; int kx=(cl&63)*16,ky=cl>>6&511;
  if(m==0){uint16_t w=vram[(by+v)&511][(bx+u/4)&1023]; return vram[ky][(kx+(w>>((u&3)*4)&15))&1023];} if(m==1){uint16_t w=vram[(by+v)&511][(bx+u/2)&1023]; return vram[ky][(kx+(w>>((u&1)*8)&255))&1023];} return vram[(by+v)&511][(bx+u)&1023]; }
static inline uint16_t modu(uint16_t t,int r,int g,int b){ int R=(t&31)*r>>7,G=(t>>5&31)*g>>7,B=(t>>10&31)*b>>7; return (R>31?31:R)|(G>31?31:G)<<5|(B>31?31:B)<<10|(t&0x8000);}
typedef struct{int x,y,u,v,r,g,b;}P;
static void tri(P a,P b,P c,int f,int cl){ int minx=a.x<b.x?a.x:b.x,maxx=a.x>b.x?a.x:b.x,miny=a.y<b.y?a.y:b.y,maxy=a.y>b.y?a.y:b.y; if(c.x<minx)minx=c.x;if(c.x>maxx)maxx=c.x;if(c.y<miny)miny=c.y;if(c.y>maxy)maxy=c.y; if(maxx-minx>1023||maxy-miny>511)return;
  int64_t A=(int64_t)(b.x-a.x)*(c.y-a.y)-(int64_t)(b.y-a.y)*(c.x-a.x); if(!A)return; if(A<0){P t=b;b=c;c=t;A=-A;} if(minx<cx0)minx=cx0;if(maxx>cx1+1)maxx=cx1+1;if(miny<cy0)miny=cy0;if(maxy>cy1+1)maxy=cy1+1;
  #define ED(p,q,x,y) ((int64_t)((q).x-(p).x)*((y)-(p).y)-(int64_t)((q).y-(p).y)*((x)-(p).x))
  #define TL(p,q) (((q).y<(p).y)||((q).y==(p).y&&(q).x>(p).x))
  int e0=TL(b,c)?0:-1,e1=TL(c,a)?0:-1,e2=TL(a,b)?0:-1;
  for(int y=miny;y<maxy;y++)for(int x=minx;x<maxx;x++){ int64_t w0=ED(b,c,x,y),w1=ED(c,a,x,y),w2=ED(a,b,x,y); if(w0+e0<0||w1+e1<0||w2+e2<0)continue;
    #define IN(k) (int)((a.k*w0+b.k*w1+c.k*w2)/A)
    int r=f&16?IN(r):a.r,g=f&16?IN(g):a.g,B=f&16?IN(b):a.b; if(f&4){uint16_t t=tex(IN(u),IN(v),cl); if(!t)continue; px(x,y,f&1?t:modu(t,r,g,B),(f&2)&&t&0x8000,tpg>>5&3);} else px(x,y,(r>>3)|(g>>3)<<5|(B>>3)<<10,f&2,tpg>>5&3); } }
int g_naoconh; static void prim(uint32_t*w,int n){ uint32_t c=w[0]>>24; int i=0; if(getenv("PRIM")&&g_vf==(uint32_t)atoi(getenv("PRIM"))){for(int k=0;k<n;k++)fprintf(stderr,"%08x ",w[k]);fputc(10,stderr);}
  while(i<n){ uint32_t*p=w+i; c=p[0]>>24; if(c>=0x20&&c<0x40){ int q=c&8?4:3,gr=c&16,tx=c&4; P v[4]; int k=1,cl=0; uint32_t col=p[0];
      for(int j=0;j<q;j++){ if(gr&&j)col=p[k++]; v[j].r=col&255;v[j].g=col>>8&255;v[j].b=col>>16&255; v[j].x=s11(p[k])+ox;v[j].y=s11(p[k]>>16)+oy;k++; if(tx){v[j].u=p[k]&255;v[j].v=p[k]>>8&255; if(j==0)cl=p[k]>>16; if(j==1)tpg=(tpg&~0x9FF)|(p[k]>>16&0x9FF); k++;} }
      if(g_desenha){ tri(v[0],v[1],v[2],c,cl); if(q==4){ if(!(gr)){v[1].r=v[0].r;v[1].g=v[0].g;v[1].b=v[0].b;} tri(v[1],v[2],v[3],c,cl);} } i+=k; }
    else if(c>=0x40&&c<0x60){ int gr=c&16; if(c&8){ i+=1; while(i<n&&(w[i]&0xF000F000)!=0x50005000)i++; i++; } else { int k=1; int x0=s11(p[k])+ox,y0=s11(p[k]>>16)+oy;k++; if(gr)k++; int x1=s11(p[k])+ox,y1=s11(p[k]>>16)+oy;k++; int dx=abs(x1-x0),dy=abs(y1-y0),m=dx>dy?dx:dy; if(g_desenha&&m<1024)for(int j=0;j<=m;j++)px(x0+(m?(x1-x0)*j/m:0),y0+(m?(y1-y0)*j/m:0),(p[0]>>3&31)|(p[0]>>11&31)<<5|(p[0]>>19&31)<<10,c&2,tpg>>5&3); i+=k; } }
    else if(c>=0x60&&c<0x80){ int k=1; int x=s11(p[k])+ox,y=s11(p[k]>>16)+oy;k++; int u=0,v=0,cl=0; if(c&4){u=p[k]&255;v=p[k]>>8&255;cl=p[k]>>16;k++;} int W,H,z=c>>3&3; if(z==0){W=p[k]&1023;H=p[k]>>16&511;k++;} else W=H=z==1?1:z==2?8:16; int r=p[0]&255,g=p[0]>>8&255,b=p[0]>>16&255;
      if(g_desenha)for(int j=0;j<H;j++)for(int h=0;h<W;h++){ if(c&4){uint16_t t=tex(u+h,v+j,cl); if(!t)continue; px(x+h,y+j,c&1?t:modu(t,r,g,b),(c&2)&&t&0x8000,tpg>>5&3);} else px(x+h,y+j,(r>>3)|(g>>3)<<5|(b>>3)<<10,c&2,tpg>>5&3);} i+=k; }
    else if(c==0x02){ int x=p[1]&0x3F0,y=p[1]>>16&511,W=((p[2]&1023)+15)&~15,H=p[2]>>16&511; for(int j=0;j<H;j++)for(int h=0;h<W;h++)vram[y+j&511][x+h&1023]=(p[0]>>3&31)|(p[0]>>11&31)<<5|(p[0]>>19&31)<<10; i+=3; }
    else if(c==0x80){ hal_gfx_move_vram(p[1]&1023,p[1]>>16&511,p[3]&1023,p[3]>>16&511,p[2]&1023,p[2]>>16&511); i+=4; }
    else if(c==0xE1){tpg=p[0]&0x3FFF;i++;} else if(c==0xE2){twmx=p[0]&31;twmy=p[0]>>5&31;twox=p[0]>>10&31;twoy=p[0]>>15&31;i++;} else if(c==0xE3){cx0=p[0]&1023;cy0=p[0]>>10&511;i++;} else if(c==0xE4){cx1=p[0]&1023;cy1=p[0]>>10&511;i++;}
    else if(c==0xE5){ox=s11(p[0]);oy=s11(p[0]>>11);i++;} else if(c==0xE6){stp=p[0]&1;chk=p[0]>>1&1;i++;} else if(c==0||c==1){i++;} else { if(!g_naoconh++)host_msg("primitiva desconhecida %08x",p[0]); break; } } }
void hal_gfx_draw_ot(uint32_t a){ int s=0; a&=0x1FFFFF; for(;;){ if(++s>60000){host_msg("lista de desenho sem fim");break;} if(a&3){host_msg("lista de desenho desalinhada %x",a);break;} uint32_t t=*ct_rw(a); int n=t>>24; if(n){uint32_t b[256];for(int i=0;i<n;i++)b[i]=*ct_rw(a+4+4*i);prim(b,n);} a=t&0xFFFFFF; if(a&0x800000)break; a&=0x1FFFFF; } host_quadro(); }
void hal_gfx_load_vram(int x,int y,int w,int h,const uint8_t*s){for(int j=0;j<h;j++)for(int i=0;i<w;i++,s+=2)vram[y+j&511][x+i&1023]=s[0]|s[1]<<8;}
void hal_gfx_load_vram_ram(int x,int y,int w,int h,uint32_t a){for(int j=0;j<h;j++)for(int i=0;i<w;i++,a+=2)vram[y+j&511][x+i&1023]=*ct_rh(a);}
void hal_gfx_store_vram(int x,int y,int w,int h,uint8_t*s){for(int j=0;j<h;j++)for(int i=0;i<w;i++,s+=2){uint16_t q=vram[y+j&511][x+i&1023];s[0]=q;s[1]=q>>8;}}
void hal_gfx_fill_vram(int x,int y,int w,int h,uint16_t c){for(int j=0;j<h;j++)for(int i=0;i<w;i++)vram[y+j&511][x+i&1023]=c;}
void hal_gfx_move_vram(int sx,int sy,int w,int h,int dx,int dy){ if(!w)w=1024;if(!h)h=512; for(int j=0;j<h;j++){uint16_t t[1024];for(int i=0;i<w;i++)t[i]=vram[sy+j&511][sx+i&1023];for(int i=0;i<w;i++)vram[dy+j&511][dx+i&1023]=t[i];}}
void hal_gfx_set_drawenv(int h){ uint32_t e=g_ct_regs.r[4]; int x=(int16_t)ct_rd16(e),y=(int16_t)ct_rd16(e+2),w=(int16_t)ct_rd16(e+4); cx0=x;cy0=y;cx1=x+w-1;cy1=y+h-1; ox=(int16_t)ct_rd16(e+8);oy=(int16_t)ct_rd16(e+10); tpg=ct_rd16(e+20); twmx=twmy=0;stp=chk=0; env_r[0]=x;env_r[1]=y;env_r[2]=w;env_r[3]=h;
  if(ct_rd8(e+24)){uint16_t c=ct_rd8(e+25)>>3|(ct_rd8(e+26)>>3)<<5|(ct_rd8(e+27)>>3)<<10; hal_gfx_fill_vram(x,y,w,h,c);} }
void hal_gfx_init(void){} uint32_t hal_gfx_last_draw_us(void){return 0;} uint32_t hal_gfx_last_wait_us(void){return 0;} void hal_gfx_set_disp_mask(int e){} void hal_gfx_suspend(void){} void hal_gfx_resume(void){} void hal_gfx_set_xscale(float s){} void hal_gfx_clear_screen(uint8_t r,uint8_t g,uint8_t b){}
void hal_diag_update(uint32_t a,uint32_t b){} void hal_diag_print(void){}
