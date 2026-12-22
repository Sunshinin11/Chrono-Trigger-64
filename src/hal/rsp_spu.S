	####################################################################
	# rsp_spu: mistura de audio do SPU no RSP (Chrono Trigger 64).
	#
	# Comandos curtos pela fila do rspq, na mesma ordem dos eventos do jogo:
	#   SpuCmd_KeyOn   : liga a voz (estado zerado, endereco inicial)
	#   SpuCmd_KeyOff  : entra na fase de release
	#   SpuCmd_Voice   : por buffer, uma voz: ADPCM (decodifica o bloco), envelope ADSR, reamostragem
	#                    linear pelo pitch, volumes L/R, soma saturada nos acumuladores
	#   SpuCmd_Advance : avanca uma voz muda no tempo (blocos/flags de fim e loop) sem produzir som
	#   SpuCmd_Finish  : intercala L/R em PCM estereo 16 bits
	# O estado de cada voz (128 bytes) vive na RDRAM; o RSP o traz por DMA para a DMEM, usa e devolve.
	####################################################################
#include <rsp_queue.inc>

.set noreorder
.set at

#define SEG_FRAMES   64
#define WIN_BYTES    280

	.data

RSPQ_BeginOverlayHeader
	RSPQ_DefineCommand SpuCmd_Advance, 20    # 0 (reservado)
	RSPQ_DefineCommand SpuCmd_Voice,   32    # 1
	RSPQ_DefineCommand SpuCmd_Finish,  12    # 2
	RSPQ_DefineCommand SpuCmd_KeyOn,   12    # 3
	RSPQ_DefineCommand SpuCmd_KeyOff,  12    # 4
	RSPQ_DefineCommand SpuCmd_Advance, 20    # 5
RSPQ_EndOverlayHeader

RSPQ_BeginSavedState
	.align 4
SPU_STATE:	.word 0, 0, 0, 0       # 0: endereco fisico da RAM do SPU (512 KiB)
RSPQ_EndSavedState

	.align 4
K_ONE:		.half 1,1,1,1,1,1,1,1

	.bss
	.align 4
VSTATE:		.ds.b 128
VARS:		.ds.b 64
BLKHDR:		.ds.b 16
SCALED:		.ds.b 64
ACCL:		.ds.b 128
ACCR:		.ds.b 128
OUTB:		.ds.b 256
WIN:		.ds.b WIN_BYTES
WORK:		.ds.b 16

	.text

	# campos do estado de voz (DMEM = RDRAM, 128 bytes)
#define ST_ADDR    (%lo(VSTATE)+0x00)
#define ST_REP     (%lo(VSTATE)+0x04)
#define ST_H1      (%lo(VSTATE)+0x08)
#define ST_H2      (%lo(VSTATE)+0x0A)
#define ST_ON      (%lo(VSTATE)+0x0C)
#define ST_ENDED   (%lo(VSTATE)+0x0D)
#define ST_PHASE   (%lo(VSTATE)+0x0E)
#define ST_PRIMED  (%lo(VSTATE)+0x0F)
#define ST_LEVEL   (%lo(VSTATE)+0x10)
#define ST_SUST    (%lo(VSTATE)+0x12)
#define ST_S0      (%lo(VSTATE)+0x14)
#define ST_S1      (%lo(VSTATE)+0x16)
#define ST_CNT     (%lo(VSTATE)+0x18)
#define ST_MACC    (%lo(VSTATE)+0x1C)
#define ST_CYCLES  (%lo(VSTATE)+0x20)
#define ST_DELTA   (%lo(VSTATE)+0x24)
#define ST_EXPO    (%lo(VSTATE)+0x28)
#define ST_INC     (%lo(VSTATE)+0x29)
#define ST_SLOW    (%lo(VSTATE)+0x2A)
#define ST_BPOS    (%lo(VSTATE)+0x2B)
#define ST_FRAC    (%lo(VSTATE)+0x2C)
#define ST_A1      (%lo(VSTATE)+0x30)
#define ST_A2      (%lo(VSTATE)+0x32)
#define ST_PITCH   (%lo(VSTATE)+0x34)
#define ST_GAIN    (%lo(VSTATE)+0x36)
#define ST_ENDX    (%lo(VSTATE)+0x38)
#define ST_BLK     (%lo(VSTATE)+0x40)

#define V_RA0      (%lo(VARS)+0x00)
#define V_RA1      (%lo(VARS)+0x04)
#define V_RA2      (%lo(VARS)+0x08)
#define V_STPTR    (%lo(VARS)+0x0C)
#define V_ACC      (%lo(VARS)+0x10)
#define V_STEP     (%lo(VARS)+0x14)
#define V_NSEG     (%lo(VARS)+0x18)
#define V_FIRST    (%lo(VARS)+0x1C)
#define V_SEG      (%lo(VARS)+0x20)
#define V_TOTAL    (%lo(VARS)+0x24)
#define V_ADV      (%lo(VARS)+0x28)
#define V_N        (%lo(VARS)+0x2C)
#define V_T        (%lo(VARS)+0x30)
#define V_CE       (%lo(VARS)+0x34)
#define V_GEN      (%lo(VARS)+0x38)
#define ST_TAG     (%lo(VSTATE)+0x78)

.macro STATE_IN
	lw s0, V_STPTR (zero)
	li s4, %lo(VSTATE)
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
.endm
.macro STATE_OUT
	lw s0, V_STPTR (zero)
	li s4, %lo(VSTATE)
	jal DMAOut
	li t0, DMA_SIZE(128, 1)
.endm

	####################################################################
	# env_params: a partir da fase e dos registradores ADSR (A1/A2) recalcula cycles/delta/expo/inc/sust
	####################################################################
env_params:
	lhu t0, ST_A1 (zero)
	lhu t1, ST_A2 (zero)
	lbu t2, ST_PHASE (zero)
	beqz t2, ep_attack
	addiu t3, t2, -1
	beqz t3, ep_decay
	addiu t3, t2, -2
	beqz t3, ep_sustain
	nop
	srl t3, t1, 5                  # release: expo=(a2>>5)&1, shift=a2&31, step=-8
	andi t3, t3, 1
	andi t4, t1, 31
	li t5, -8
	b ep_common
	li t6, 0
ep_attack:
	srl t3, t0, 15                 # expo=(a1>>15)&1, shift=(a1>>10)&31, step=7-((a1>>8)&3)
	andi t3, t3, 1
	srl t4, t0, 10
	andi t4, t4, 31
	srl t5, t0, 8
	andi t5, t5, 3
	li t7, 7
	sub t5, t7, t5
	b ep_common
	li t6, 1
ep_decay:
	li t3, 1                       # expo=1, shift=(a1>>4)&15, step=-8
	srl t4, t0, 4
	andi t4, t4, 15
	li t5, -8
	b ep_common
	li t6, 0
ep_sustain:
	srl t3, t1, 15                 # expo=(a2>>15)&1, inc=!((a2>>14)&1), shift=(a2>>8)&31
	andi t3, t3, 1
	srl t6, t1, 14
	andi t6, t6, 1
	xori t6, t6, 1
	srl t4, t1, 8
	andi t4, t4, 31
	srl t5, t1, 6
	andi t5, t5, 3
	beqz t6, 1f
	li t7, 7
	b ep_common
	sub t5, t7, t5                 # inc: 7-q
1:	addiu t5, t5, -8               # dec: -8+q
ep_common:
	sb t3, ST_EXPO (zero)
	sb t6, ST_INC (zero)
	addiu t7, t4, -11              # cycles = 1 << (shift>11 ? shift-11 : 0)
	bgtz t7, 1f
	li t8, 1
	li t7, 0
1:	sllv t8, t8, t7
	sw t8, ST_CYCLES (zero)
	li t7, 11                      # delta = step << (shift<11 ? 11-shift : 0)
	sub t7, t7, t4
	bgtz t7, 2f
	nop
	li t7, 0
2:	sllv t5, t5, t7
	sw t5, ST_DELTA (zero)
	andi t7, t0, 0xF               # sustain = ((a1&15)+1)<<11
	addiu t7, t7, 1
	sll t7, t7, 11
	jr ra
	sh t7, ST_SUST (zero)

	####################################################################
	# env_apply: um passo do envelope
	####################################################################
env_apply:
	sw ra, V_RA2 (zero)
	lw t0, ST_DELTA (zero)
	lh t1, ST_LEVEL (zero)
	lbu t2, ST_EXPO (zero)
	lbu t3, ST_INC (zero)
	beqz t2, ea_noexpo
	nop
	beqz t3, ea_expdec
	nop
	li t4, 0x6000                  # subida exponencial desacelera acima de 0x6000
	slt t4, t4, t1
	beqz t4, ea_noexpo
	nop
	lbu t4, ST_SLOW (zero)
	addiu t4, t4, 1
	slti t5, t4, 4
	bnez t5, ea_slowret
	sb t4, ST_SLOW (zero)
	sb zero, ST_SLOW (zero)
	b ea_noexpo
	nop
ea_slowret:
	lw ra, V_RA2 (zero)
	jr ra
	nop
ea_expdec:
	sll t4, t1, 1                  # delta = (delta*level) >> 15 = (delta*(2*level)) >> 16
	mtc2 t0, $v13.e0
	mtc2 t4, $v14.e0
	vmudm $v15, $v13, $v14.e0
	mfc2 t0, $v15.e0
ea_noexpo:
	add t1, t1, t0
	bgez t1, 1f
	nop
	li t1, 0
1:	li t4, 0x7FFF
	slt t5, t4, t1
	beqz t5, 2f
	nop
	move t1, t4
2:	sh t1, ST_LEVEL (zero)
	lbu t2, ST_PHASE (zero)
	bnez t2, ea_p1
	nop
	bne t1, t4, ea_done            # fase 0: ao chegar em 0x7FFF vai para a fase 1
	nop
	li t2, 1
	sb t2, ST_PHASE (zero)
	jal env_params
	nop
	b ea_done
	nop
ea_p1:
	addiu t3, t2, -1
	bnez t3, ea_p3
	nop
	lhu t5, ST_SUST (zero)          # fase 1: ao descer ate o sustain vai para a fase 2
	slt t5, t5, t1
	bnez t5, ea_done
	nop
	li t2, 2
	sb t2, ST_PHASE (zero)
	jal env_params
	nop
	b ea_done
	nop
ea_p3:
	addiu t3, t2, -3
	bnez t3, ea_done
	nop
	bnez t1, ea_done               # fase 3 (release): nivel 0 desliga a voz
	nop
	sb zero, ST_ON (zero)
ea_done:
	lw ra, V_RA2 (zero)
	jr ra
	nop

	####################################################################
	# dec_pred: v1 = termo do nibble; a1=h1, a2=h2, t5=filtro. Devolve a amostra em v1, grava no bloco (t8)
	####################################################################
dec_pred:
	beqz t5, dp_done
	addiu t0, t5, -1
	beqz t0, dp_f1
	addiu t0, t5, -2
	beqz t0, dp_f2
	addiu t0, t5, -3
	beqz t0, dp_f3
	nop
	sll t0, a1, 7                  # filtro 4: 122*h1 - 60*h2
	sll t1, a1, 3
	sub t0, t0, t1
	sll t1, a1, 1
	add t0, t0, t1
	sll t1, a2, 6
	sub t0, t0, t1
	sll t1, a2, 2
	add t0, t0, t1
	b dp_add
	nop
dp_f1:
	sll t0, a1, 6                  # filtro 1: 60*h1
	sll t1, a1, 2
	b dp_add
	sub t0, t0, t1
dp_f2:
	sll t0, a1, 7                  # filtro 2: 115*h1 - 52*h2
	sll t1, a1, 4
	sub t0, t0, t1
	sll t1, a1, 1
	add t0, t0, t1
	add t0, t0, a1
	sll t1, a2, 5
	sub t0, t0, t1
	sll t1, a2, 4
	sub t0, t0, t1
	sll t1, a2, 2
	b dp_add
	sub t0, t0, t1
dp_f3:
	sll t0, a1, 6                  # filtro 3: 98*h1 - 55*h2
	sll t1, a1, 5
	add t0, t0, t1
	sll t1, a1, 1
	add t0, t0, t1
	sll t1, a2, 6
	sub t0, t0, t1
	sll t1, a2, 3
	add t0, t0, t1
	add t0, t0, a2
dp_add:
	addiu t0, t0, 32
	sra t0, t0, 6
	add v1, v1, t0
dp_done:
	li t0, 32767
	slt t1, t0, v1
	beqz t1, 1f
	nop
	move v1, t0
1:	li t0, -32768
	slt t1, v1, t0
	beqz t1, 2f
	nop
	move v1, t0
2:	move a2, a1
	move a1, v1
	sh v1, 0(t8)
	jr ra
	addiu t8, t8, 2

	####################################################################
	# decode_block: decodifica o bloco ADPCM em ST_ADDR (28 amostras em ST_BLK)
	####################################################################
decode_block:
	sw ra, V_RA1 (zero)
	lw s0, %lo(SPU_STATE) (zero)
	lw t3, ST_ADDR (zero)
	add s0, s0, t3
	li s4, %lo(BLKHDR)
	jal DMAIn
	li t0, DMA_SIZE(16, 1)
	lbu t3, %lo(BLKHDR)+0 (zero)
	lbu a3, %lo(BLKHDR)+1 (zero)  # flags
	andi t4, t3, 0xF               # shift (>12 vira 9)
	srl t5, t3, 4
	andi t5, t5, 7                 # filtro (>4 vira 4)
	slti t6, t4, 13
	bnez t6, 1f
	nop
	li t4, 9
1:	slti t6, t5, 5
	bnez t6, 2f
	nop
	li t5, 4
2:	andi t6, a3, 4                 # inicio de loop
	beqz t6, 3f
	nop
	lw t7, ST_ADDR (zero)
	sw t7, ST_REP (zero)
3:	addiu t4, t4, 16               # deslocamento total do nibble
	lh a1, ST_H1 (zero)
	lh a2, ST_H2 (zero)
	# cache de blocos decodificados na RDRAM: chave = (endereco, h1, h2, geracao); 64 bytes = 28 amostras + etiqueta
	lw t0, ST_ADDR (zero)
	srl t1, t0, 4
	sll t2, a1, 3
	xor t1, t1, t2
	sll t2, a2, 7
	xor t1, t1, t2
	andi t1, t1, 4095
	sll t1, t1, 6
	lw s0, %lo(SPU_STATE)+4 (zero)
	add s0, s0, t1
	sw s0, V_CE (zero)
	li s4, %lo(VSTATE)+0x40
	jal DMAIn
	li t0, DMA_SIZE(64, 1)
	lw t0, ST_ADDR (zero)
	lw t1, V_GEN (zero)
	sll t1, t1, 19
	or t0, t0, t1                  # etiqueta 0 = endereco | geracao<<19
	sll t1, a1, 16
	andi t2, a2, 0xFFFF
	or t1, t1, t2                  # etiqueta 1 = (h1<<16)|h2
	lw t2, ST_TAG (zero)
	bne t2, t0, db_miss
	lw t2, (%lo(VSTATE)+0x7C) (zero)
	bne t2, t1, db_miss
	nop
	lh a1, (%lo(VSTATE)+0x76) (zero)        # acerto: o bloco ja esta em ST_BLK
	b db_done
	lh a2, (%lo(VSTATE)+0x74) (zero)
db_miss:
	sw t0, ST_TAG (zero)
	sw t1, (%lo(VSTATE)+0x7C) (zero)
	li t7, %lo(BLKHDR)+2
	li t8, %lo(VSTATE)+0x40
	li t9, 14
db_byte:
	lbu v0, 0(t7)
	sll v1, v0, 28
	srav v1, v1, t4
	jal dec_pred
	nop
	andi v1, v0, 0xF0
	sll v1, v1, 24
	srav v1, v1, t4
	jal dec_pred
	addiu t7, t7, 1
	addiu t9, t9, -1
	bnez t9, db_byte
	nop
	lw s0, V_CE (zero)             # grava o bloco decodificado no cache
	li s4, %lo(VSTATE)+0x40
	jal DMAOut
	li t0, DMA_SIZE(64, 1)
db_done:
	sh a1, ST_H1 (zero)
	sh a2, ST_H2 (zero)
	sb zero, ST_BPOS (zero)
	andi t0, a3, 1                 # fim de bloco de loop
	beqz t0, db_next
	li t0, 1
	sw t0, ST_ENDX (zero)
	andi t0, a3, 2
	beqz t0, db_end
	nop
	lw t1, ST_REP (zero)
	b db_ret
	sw t1, ST_ADDR (zero)
db_end:
	li t1, 1
	b db_ret
	sb t1, ST_ENDED (zero)
db_next:
	lw t1, ST_ADDR (zero)
	addiu t1, t1, 16
	li t2, 0x7FFFF
	and t1, t1, t2
	sw t1, ST_ADDR (zero)
db_ret:
	lw ra, V_RA1 (zero)
	jr ra
	nop

	####################################################################
	# fill: s1 = amostras a gerar, s3 = destino DMEM (0 = descartar), s5 = passo de envelope 16.16 por amostra,
	#       s6 = ganho*2. Gera amostras na taxa da voz (sem reamostrar), como voice_fill da CPU.
	####################################################################
fill:
	sw ra, V_RA0 (zero)
	lbu t0, ST_ON (zero)
	bnez t0, fl_on
	nop
	b fl_zero_rest
	nop
fl_on:
	jal env_params
	nop
fl_loop:
	blez s1, fl_ret
	nop
	lbu t0, ST_ON (zero)
	beqz t0, fl_zero_rest
	nop
	lh t0, ST_LEVEL (zero)         # voz muda: nivel 0 e sem como subir
	bnez t0, fl_active
	nop
	lbu t1, ST_PHASE (zero)
	li t2, 3
	beq t1, t2, fl_muted
	li t2, 2
	bne t1, t2, fl_active
	nop
	lbu t3, ST_INC (zero)
	bnez t3, fl_active
	nop
fl_muted:
	lbu t0, ST_BPOS (zero)
	slti t1, t0, 28
	bnez t1, fm_run
	nop
	lw s0, %lo(SPU_STATE) (zero)
	lw t3, ST_ADDR (zero)
	add s0, s0, t3
	li s4, %lo(BLKHDR)
	jal DMAIn
	li t0, DMA_SIZE(16, 1)
	lbu t3, %lo(BLKHDR)+1 (zero)
	andi t0, t3, 4
	beqz t0, 1f
	nop
	lw t1, ST_ADDR (zero)
	sw t1, ST_REP (zero)
1:	sb zero, ST_BPOS (zero)
	andi t0, t3, 1
	beqz t0, fm_next
	li t0, 1
	sw t0, ST_ENDX (zero)
	andi t0, t3, 2
	beqz t0, fm_end
	nop
	lw t1, ST_REP (zero)
	b fm_run
	sw t1, ST_ADDR (zero)
fm_end:
	li t1, 1
	sb t1, ST_ENDED (zero)
	sb zero, ST_ON (zero)
	b fm_run
	sh zero, ST_LEVEL (zero)
fm_next:
	lw t1, ST_ADDR (zero)
	addiu t1, t1, 16
	li t2, 0x7FFFF
	and t1, t1, t2
	sw t1, ST_ADDR (zero)
fm_run:
	lbu t0, ST_BPOS (zero)
	li t1, 28
	sub t1, t1, t0                 # m = min(28-bpos, resto)
	slt t2, s1, t1
	beqz t2, 1f
	nop
	move t1, s1
1:	add t0, t0, t1
	sb t0, ST_BPOS (zero)
	sub s1, s1, t1
	lw t2, ST_MACC (zero)          # macc = (macc + inc16*m) & 0xFFFF
	move t3, t1
2:	add t2, t2, s5
	addiu t3, t3, -1
	bgtz t3, 2b
	nop
	andi t2, t2, 0xFFFF
	sw t2, ST_MACC (zero)
	beqz s3, fl_loop
	nop
3:	sh zero, 0(s3)
	addiu t1, t1, -1
	bgtz t1, 3b
	addiu s3, s3, 2
	b fl_loop
	nop
fl_active:
	lbu t0, ST_BPOS (zero)
	slti t1, t0, 28
	bnez t1, fa_have
	nop
	lbu t1, ST_ENDED (zero)
	beqz t1, fa_dec
	nop
	sb zero, ST_ON (zero)
	sh zero, ST_LEVEL (zero)
	b fl_loop
	nop
fa_dec:
	jal decode_block
	nop
fa_have:
	lbu t0, ST_BPOS (zero)
	li t1, 28
	sub t1, t1, t0                 # n = min(28-bpos, resto)
	slt t2, s1, t1
	beqz t2, 1f
	nop
	move t1, s1
1:	sw t1, V_N (zero)
	lw t2, ST_MACC (zero)          # macc += inc16*n; passos = macc>>16
	move t3, t1
2:	add t2, t2, s5
	addiu t3, t3, -1
	bgtz t3, 2b
	nop
	srl t4, t2, 16
	andi t2, t2, 0xFFFF
	sw t2, ST_MACC (zero)
	sw t4, V_T (zero)
fa_steps:
	lw t4, V_T (zero)
	beqz t4, fa_scale
	nop
	lw t0, ST_CNT (zero)
	lw t1, ST_CYCLES (zero)
	sub t2, t1, t0                 # passos ate o proximo tick do envelope
	bgtz t2, 1f
	nop
	li t2, 1
1:	slt t3, t4, t2
	beqz t3, 2f
	nop
	add t0, t0, t4                 # nao chega ao tick: so avanca o contador
	sw t0, ST_CNT (zero)
	sw zero, V_T (zero)
	b fa_scale
	nop
2:	sub t4, t4, t2
	sw t4, V_T (zero)
	sw zero, ST_CNT (zero)
	jal env_apply
	nop
	lbu t0, ST_ON (zero)
	bnez t0, fa_steps
	nop
	b fa_scale
	nop
fa_scale:
	lh t0, ST_LEVEL (zero)         # lev = (level*gain*2)>>16 ; amostra = (blk*lev*2)>>16
	mtc2 t0, $v13.e0
	mtc2 s6, $v14.e0
	vmudm $v15, $v13, $v14.e0
	mfc2 t0, $v15.e0
	sll t0, t0, 1
	mtc2 t0, $v16.e0
	li t5, %lo(VSTATE)+0x40
	li t6, %lo(SCALED)
	lqv $v17, 0, 0x00,t5
	lqv $v18, 0, 0x10,t5
	lqv $v19, 0, 0x20,t5
	lqv $v20, 0, 0x30,t5
	vmudm $v17, $v17, $v16.e0
	vmudm $v18, $v18, $v16.e0
	vmudm $v19, $v19, $v16.e0
	vmudm $v20, $v20, $v16.e0
	sqv $v17, 0, 0x00,t6
	sqv $v18, 0, 0x10,t6
	sqv $v19, 0, 0x20,t6
	sqv $v20, 0, 0x30,t6
	lbu t0, ST_BPOS (zero)
	lw t1, V_N (zero)
	add t2, t0, t1
	sb t2, ST_BPOS (zero)
	sub s1, s1, t1
	beqz s3, fl_loop
	sll t5, t0, 1
	addiu t5, t5, %lo(SCALED)
1:	lh t6, 0(t5)
	sh t6, 0(s3)
	addiu t5, t5, 2
	addiu t1, t1, -1
	bgtz t1, 1b
	addiu s3, s3, 2
	b fl_loop
	nop
fl_zero_rest:
	beqz s3, fl_ret
	nop
1:	blez s1, fl_ret
	nop
	sh zero, 0(s3)
	addiu s1, s1, -1
	b 1b
	addiu s3, s3, 2
fl_ret:
	lw ra, V_RA0 (zero)
	jr ra
	nop

	####################################################################
	# SpuCmd_KeyOn: a1 = estado (RDRAM), a2 = endereco inicial (bytes na RAM do SPU)
	####################################################################
SpuCmd_KeyOn:
	sw a1, V_STPTR (zero)
	li t0, %lo(VSTATE)
	sqv $v00, 0, 0x00,t0
	sqv $v00, 0, 0x10,t0
	sqv $v00, 0, 0x20,t0
	sqv $v00, 0, 0x30,t0
	sqv $v00, 0, 0x40,t0
	sqv $v00, 0, 0x50,t0
	sqv $v00, 0, 0x60,t0
	sqv $v00, 0, 0x70,t0
	li t1, 1
	sb t1, ST_ON (zero)
	sw a2, ST_ADDR (zero)
	sw a2, ST_REP (zero)
	li t1, 28
	sb t1, ST_BPOS (zero)
	STATE_OUT
	j RSPQ_Loop
	nop

	####################################################################
	# SpuCmd_KeyOff: a1 = estado, a2 = (a1<<16)|a2 dos registradores ADSR
	####################################################################
SpuCmd_KeyOff:
	sw a1, V_STPTR (zero)
	STATE_IN
	srl t0, a2, 16
	sh t0, ST_A1 (zero)
	sh a2, ST_A2 (zero)
	lbu t0, ST_ON (zero)
	beqz t0, ko_out
	nop
	lbu t0, ST_PHASE (zero)
	li t1, 3
	beq t0, t1, ko_out
	nop
	sb t1, ST_PHASE (zero)
	sw zero, ST_CNT (zero)
	jal env_params
	nop
ko_out:
	STATE_OUT
	j RSPQ_Loop
	nop

	####################################################################
	# SpuCmd_Advance: a0 = cmd, a1 = estado, a2 = amostras a avancar, a3 = (a1<<16)|a2 ; +0x10 = pitch
	####################################################################
SpuCmd_Advance:
	andi t0, a0, 0xFFFF
	sw t0, V_GEN (zero)
	sw a1, V_STPTR (zero)
	STATE_IN
	srl t0, a3, 16
	sh t0, ST_A1 (zero)
	sh a3, ST_A2 (zero)
	lw t0, CMD_ADDR(0x10, 0x14)
	sh t0, ST_PITCH (zero)
	sll s5, t0, 4
	li s6, 0
	move s1, a2
	li s3, 0
	jal fill
	nop
	STATE_OUT
	j RSPQ_Loop
	nop

	####################################################################
	# SpuCmd_Voice
	#  a0 = cmd | bit23 "primeira voz do buffer" | bits22:16 nseg
	#  a1 = estado da voz (RDRAM), a2 = acumuladores (L: 2048 bytes, depois R), a3 = passo 16.16 por amostra de saida
	#  +0x10 ganho L (0..65535), +0x14 ganho R, +0x18 = (a1<<16)|a2 dos registradores ADSR, +0x1C = (pitch<<16)|ganho
	####################################################################
#define r_pos   s2
#define r_step  s7
#define vK1     $v01
#define vA0     $v02
#define vA1     $v03
#define vF      $v04
#define vNF     $v05
#define vT      $v06
#define vM      $v07
#define vL      $v08
#define vR      $v09
#define vGL     $v10
#define vGR     $v11
#define vAC     $v12

.macro VLANE j
	srl t0, r_pos, 16
	sll t0, t0, 1
	lh t1, %lo(WIN)(t0)
	lh t2, %lo(WIN)+2(t0)
	andi t3, r_pos, 0xFFFF
	mtc2 t1, vA0.e\j
	mtc2 t2, vA1.e\j
	mtc2 t3, vF.e\j
	add r_pos, r_pos, r_step
.endm

SpuCmd_Voice:
	andi t0, a0, 0xFFFF
	sw t0, V_GEN (zero)
	srl t0, a0, 16
	andi t0, t0, 0x7F
	sw t0, V_NSEG (zero)
	srl t0, a0, 23
	andi t0, t0, 1
	sw t0, V_FIRST (zero)
	sw a1, V_STPTR (zero)
	sw a2, V_ACC (zero)
	sw a3, V_STEP (zero)
	lw t0, CMD_ADDR(0x10, 0x20)
	lw t1, CMD_ADDR(0x14, 0x20)
	mtc2 t0, vGL.e0
	mtc2 t1, vGR.e0
	STATE_IN
	lw t0, CMD_ADDR(0x18, 0x20)
	srl t1, t0, 16
	sh t1, ST_A1 (zero)
	sh t0, ST_A2 (zero)
	lw t0, CMD_ADDR(0x1C, 0x20)
	srl t1, t0, 16
	sh t1, ST_PITCH (zero)
	andi t0, t0, 0xFFFF
	sh t0, ST_GAIN (zero)
	sll s5, t1, 4                  # passo de envelope por amostra de origem = pitch/0x1000 em 16.16
	slti t2, t0, 32767
	bnez t2, 1f
	nop
	li t0, 32767
1:	sll s6, t0, 1                  # ganho*2
	li t0, %lo(K_ONE)
	lqv vK1, 0, 0,t0
	lbu t0, ST_PRIMED (zero)
	bnez t0, voice_start
	nop
	li s1, 2                       # voz nova: pre-carrega o par s0,s1 (como a CPU)
	li s3, %lo(WIN)
	jal fill
	nop
	lh t0, %lo(WIN)+0 (zero)
	lh t1, %lo(WIN)+2 (zero)
	sh t0, ST_S0 (zero)
	sh t1, ST_S1 (zero)
	li t0, 1
	sb t0, ST_PRIMED (zero)
voice_start:
	sw zero, V_SEG (zero)
voice_seg:
	lw t0, ST_FRAC (zero)
	lw t1, V_STEP (zero)
	sll t2, t1, 6
	add t3, t0, t2                 # total = frac + 64*step
	sw t3, V_TOTAL (zero)
	srl t4, t3, 16
	sw t4, V_ADV (zero)
	lh t5, ST_S0 (zero)
	lh t6, ST_S1 (zero)
	sh t5, %lo(WIN)+0 (zero)
	sh t6, %lo(WIN)+2 (zero)
	beqz t4, voice_nofill
	move s1, t4
	li s3, %lo(WIN)+4
	jal fill
	nop
voice_nofill:
	lw t4, V_ADV (zero)
	sll t4, t4, 1
	lh t5, %lo(WIN)(t4)
	lh t6, %lo(WIN)+2(t4)
	sh t5, ST_S0 (zero)
	sh t6, ST_S1 (zero)
	# acumuladores do segmento
	lw t9, V_SEG (zero)
	sll t8, t9, 7
	lw t0, V_FIRST (zero)
	bnez t0, vs_zero
	lw s0, V_ACC (zero)
	add s0, s0, t8
	li s4, %lo(ACCL)
	jal DMAInAsync
	li t0, DMA_SIZE(128, 1)
	lw s0, V_ACC (zero)
	sll t8, t9, 7
	add s0, s0, t8
	addiu s0, s0, 2048
	li s4, %lo(ACCR)
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
	b vs_mix
	nop
vs_zero:
	li s4, %lo(ACCL)
	sqv $v00, 0, 0x00,s4
	sqv $v00, 0, 0x10,s4
	sqv $v00, 0, 0x20,s4
	sqv $v00, 0, 0x30,s4
	sqv $v00, 0, 0x40,s4
	sqv $v00, 0, 0x50,s4
	sqv $v00, 0, 0x60,s4
	sqv $v00, 0, 0x70,s4
	sqv $v00, 0, 0x80,s4
	sqv $v00, 0, 0x90,s4
	sqv $v00, 0, 0xA0,s4
	sqv $v00, 0, 0xB0,s4
	sqv $v00, 0, 0xC0,s4
	sqv $v00, 0, 0xD0,s4
	sqv $v00, 0, 0xE0,s4
	sqv $v00, 0, 0xF0,s4
vs_mix:
	lw r_pos, ST_FRAC (zero)
	lw r_step, V_STEP (zero)
	li s8, %lo(ACCL)
	li s0, 8
voice_grp:
	VLANE 0
	VLANE 1
	VLANE 2
	VLANE 3
	VLANE 4
	VLANE 5
	VLANE 6
	VLANE 7
	vnor vNF, vF, $v00
	vmudm vT, vA0, vNF
	vmadn vT, vK1, vA0
	vmadm vM, vA1, vF
	vmudm vL, vM, vGL.e0
	vmudm vR, vM, vGR.e0
	lqv vAC, 0, 0,s8
	vadd vAC, vAC, vL
	sqv vAC, 0, 0,s8
	addiu t0, s8, 128
	lqv vAC, 0, 0,t0
	vadd vAC, vAC, vR
	sqv vAC, 0, 0,t0
	addiu s0, s0, -1
	bnez s0, voice_grp
	addiu s8, s8, 16
	lw t0, V_TOTAL (zero)
	andi t0, t0, 0xFFFF
	sw t0, ST_FRAC (zero)
	lw t9, V_SEG (zero)
	sll t8, t9, 7
	lw s0, V_ACC (zero)
	add s0, s0, t8
	li s4, %lo(ACCL)
	jal DMAOutAsync
	li t0, DMA_SIZE(128, 1)
	lw s0, V_ACC (zero)
	lw t9, V_SEG (zero)
	sll t8, t9, 7
	add s0, s0, t8
	addiu s0, s0, 2048
	li s4, %lo(ACCR)
	jal DMAOut
	li t0, DMA_SIZE(128, 1)
	lw t9, V_SEG (zero)
	addiu t9, t9, 1
	sw t9, V_SEG (zero)
	lw t0, V_NSEG (zero)
	bne t9, t0, voice_seg
	nop
	# estado de volta; a bandeira ENDX e a vida da voz sobem para a CPU
	STATE_OUT
	j RSPQ_Loop
	nop

	####################################################################
	# SpuCmd_Finish: a0 = cmd | nseg<<16; a1 = acumuladores; a2 = saida PCM estereo intercalada
	####################################################################
SpuCmd_Finish:
	srl t0, a0, 16
	andi t0, t0, 0x7F
	sw t0, V_NSEG (zero)
	sw a1, V_ACC (zero)
	sw a2, V_STPTR (zero)
	sw zero, V_SEG (zero)
fin_seg:
	lw t9, V_SEG (zero)
	sll t8, t9, 7
	lw s0, V_ACC (zero)
	add s0, s0, t8
	li s4, %lo(ACCL)
	jal DMAInAsync
	li t0, DMA_SIZE(128, 1)
	lw s0, V_ACC (zero)
	lw t9, V_SEG (zero)
	sll t8, t9, 7
	add s0, s0, t8
	addiu s0, s0, 2048
	li s4, %lo(ACCR)
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
	li t4, %lo(ACCL)
	li t5, %lo(ACCR)
	li t6, %lo(OUTB)
	li t7, SEG_FRAMES
fin_lp:
	lh t0, 0(t4)
	lh t1, 0(t5)
	sh t0, 0(t6)
	sh t1, 2(t6)
	addiu t4, t4, 2
	addiu t5, t5, 2
	addiu t7, t7, -1
	bnez t7, fin_lp
	addiu t6, t6, 4
	lw t9, V_SEG (zero)
	sll t8, t9, 8
	lw s0, V_STPTR (zero)
	add s0, s0, t8
	li s4, %lo(OUTB)
	jal DMAOut
	li t0, DMA_SIZE(256, 1)
	lw t9, V_SEG (zero)
	addiu t9, t9, 1
	sw t9, V_SEG (zero)
	lw t0, V_NSEG (zero)
	bne t9, t0, fin_seg
	nop
	j RSPQ_Loop
	nop
