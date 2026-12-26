const ct_ind_t *kok_dispatch(uint32_t);
const ct_ind_t *minigame_dispatch(uint32_t);
const ct_ind_t *movie_dispatch(uint32_t);
const ct_ind_t *mc_read_dispatch(uint32_t);
const ct_ind_t *menu_dispatch(uint32_t);
const ct_ind_t *kaz_dispatch(uint32_t);
const ct_ind_t *mc_write_dispatch(uint32_t);
const ct_ind_t *mc_systm_dispatch(uint32_t);
const ct_ind_t *warp_dispatch(uint32_t);
const ct_ind_t *omake_dispatch(uint32_t);
const ct_ind_t *staff_dispatch(uint32_t);
const ct_ind_t *sysdemo_dispatch(uint32_t);
const ct_ind_t *btl_dispatch(uint32_t);
const ct_ind_t *(*host_ovl(int i))(uint32_t){ static const ct_ind_t *(*const t[])(uint32_t)={0,kok_dispatch,minigame_dispatch,movie_dispatch,mc_read_dispatch,menu_dispatch,kaz_dispatch,mc_write_dispatch,mc_systm_dispatch,warp_dispatch,omake_dispatch,staff_dispatch,sysdemo_dispatch,btl_dispatch}; return i<14?t[i]:0; }
