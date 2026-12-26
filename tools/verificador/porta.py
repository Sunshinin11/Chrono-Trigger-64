# copia o HAL para o computador: memoria em ordem do PSX (little-endian), sem libdragon
import re,os,shutil
H=os.path.dirname(os.path.abspath(__file__))+'/'; W=os.path.abspath(H+'../..')+'/'
os.makedirs(H+'src/hal',exist_ok=True); os.makedirs(H+'src/save',exist_ok=True); os.makedirs(H+'inc',exist_ok=True)
def put(p,s):
    if not os.path.exists(p) or open(p).read()!=s: open(p,'w').write(s)
for f in ('ct_state.h','psx_lz16.h'): put(H+'src/'+f,open(W+'src/'+f).read())
h=open(W+'src/hal/hal_native_rt.h').read()
h=h.replace("extern uint8_t g_ct_scratch[0x1000];","#define g_ct_scratch ((uint8_t *)0x1F800000U)\n")
h=h.replace("(a & 0x1FFFFFU) ^ 3U","(a & 0x1FFFFFU)").replace("(a & 0x1FFFFFU) ^ 2U","(a & 0x1FFFFFU)").replace("(o + (uint32_t)i) ^ 3U","(o + (uint32_t)i)").replace("so ^ 3U","so")
h=h.replace("(uint32_t)(a) ^ 3U","(uint32_t)(a)").replace("(uint32_t)(a) ^ 2U","(uint32_t)(a)")
h=h.replace("#define CT_SPR16(b, K) ((uint32_t)*(const ct_u16a *)((b) + (K)))","#define CT_SPR16(b, K) ((uint32_t)*(const ct_u16a *)((uintptr_t)((b) + (K)) ^ 2U))")
h=h.replace("#define CT_SPR8(b, K)  ((uint32_t)*(const ct_u8a *)((b) + (K)))","#define CT_SPR8(b, K)  ((uint32_t)*(const ct_u8a *)((uintptr_t)((b) + (K)) ^ 3U))")
h=h.replace("(*(ct_u16a *)((b) + (K)) = (v))","(*(ct_u16a *)((uintptr_t)((b) + (K)) ^ 2U) = (v))").replace("(*(ct_u8a *)((b) + (K)) = (v))","(*(ct_u8a *)((uintptr_t)((b) + (K)) ^ 3U) = (v))")
assert '^ 3U' in h; put(H+'src/hal/hal_native_rt.h',h)
c=open(W+'src/hal/hal_native_rt.c').read()
def corpo(nome_re,novo):   # troca a funcao inteira
    global c
    m=re.search(nome_re,c); assert m,nome_re
    i=c.index('{',m.start()); d=0; j=i
    while True:
        if c[j]=='{': d+=1
        elif c[j]=='}':
            d-=1
            if d==0: break
        j+=1
    c=c[:m.start()]+novo+c[j+1:]
corpo(r'void \*__wrap_memalign\(','')
corpo(r'void __wrap_free\(','')
corpo(r'void ct_ovl_swap\(void\)','void ct_ovl_swap(void) { g_ct_active_ovl = g_ct_pending_ovl; memset(s_jc, 0, sizeof s_jc); g_ct_ovl_dispatch = host_ovl(g_ct_active_ovl); }')
corpo(r'static void tlb_set\(',''); corpo(r'void ct_tlb_init\(void\)','void ct_tlb_init(void) {}')
corpo(r'void ct_indirect_dispatch\(uint32_t addr\)','''void ct_indirect_dispatch(uint32_t addr) {
    if (g_interp) { interp_call(addr); return; }
    const ct_ind_t *e;
    if (addr < 0x8009FC00U) e = ct_ind_find(slus_ind, slus_ind_n, addr);
    else { if (g_ct_pending_ovl != g_ct_active_ovl) ct_ovl_swap(); e = g_ct_ovl_dispatch ? g_ct_ovl_dispatch(addr) : NULL; }
    if (!e) { host_unres(addr); ct_unresolved_call(addr); return; }
    ind_run(e);
}''')
c=re.sub(r'uint8_t\s+g_ct_scratch\[0x1000\][^;]*;[^\n]*','',c); c=re.sub(r'static uint8_t s_arena\[[^;]*;','static int s_ovl_loading;',c)
c=c.replace('__builtin_bswap32(*ct_rw(addr))','(*ct_rw(addr))').replace('__builtin_bswap32(*(const uint32_t *)s)','(*(const uint32_t *)s)').replace('((a) ^ 2U))','(a))')
c=c.replace('{ const unsigned h = (addr >> 2) & 255; if (s_jc[h].a == addr','{ const unsigned h = (addr >> 2) & 255; if (!g_interp && s_jc[h].a == addr')
c=c.replace('extern void *__real_memalign(size_t, size_t); extern void __real_free(void *);','')
c=c.replace('#include <dlfcn.h>','').replace('{ void *h = dlopen("rom:/novl/movie.dso", RTLD_LOCAL); if (h) dlclose(h); }','')
c=c.replace('ct_state_t g_ct;','ct_state_t g_ct;\nextern int g_interp; void interp_call(uint32_t); void host_unres(uint32_t); extern const ct_ind_t *(*host_ovl(int))(uint32_t);\n',1)
put(H+'src/hal/hal_native_rt.c',c)
q=open(W+'src/hal/hal_psyq_direct.c').read(); assert 'if (draw) hal_gfx_set_drawenv' in q; put(H+'src/hal/hal_psyq_direct.c',q.replace('if (draw) hal_gfx_set_drawenv','if (!draw) hal_gfx_set_drawenv'))
for f in ('hal_psyq_direct.h','hal_mcard.c','hal_mcard.h','hal.h','hal_pad.c','ct_lang.h'): put(H+'src/hal/'+f,open(W+'src/hal/'+f).read())
d=open(W+'src/hal/hal_cd_dfs.c').read()
d=d.replace('dfs_read(hdr, 1, 20, fd) != 20 ||','dfs_read(hdr, 1, 20, fd) != 20 || (bs(hdr, 5), 0) ||').replace('dfs_read(&u, 1, 4, fd);','dfs_read(&u, 1, 4, fd); bs(&u, 1);').replace('dfs_read(t, 1, 12, fd);','dfs_read(t, 1, 12, fd); bs(t, 3);')
d=d.replace('/* ---- arquivos em blocos','static void bs(uint32_t *v, int n) { while (n--) { *v = __builtin_bswap32(*v); v++; } }\n/* ---- arquivos em blocos',1)
put(H+'src/hal/hal_cd_dfs.c',d)

put(H+'src/hal/ct_lang.c',open(W+'src/hal/ct_lang.c').read())
