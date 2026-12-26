	####################################################################
	# rsp_rev: eco (reverb) do SPU do PSX e soma final, no RSP.
	#
	# RevCmd_Mix: a1 = bloco de parametros na RDRAM (ver revpar_t em hal_spu.c). Para cada trecho de 64 quadros:
	#   entrada das vozes com eco e das vozes secas -> meia taxa (22,05 kHz) -> reflexoes, 4 pentes, 2 passa-tudo -> taxa cheia -> PCM estereo
	# A area de trabalho do eco e a mesma do PSX: o fim da RAM do SPU, usada como anel (aqui em 16 bits big-endian).
	####################################################################
#include <rsp_queue.inc>

.set noreorder
.set at

	.data
RSPQ_BeginOverlayHeader
	RSPQ_DefineCommand RevCmd_Mix, 8     # 0
	RSPQ_DefineCommand RevCmd_Mix, 8     # 1
RSPQ_EndOverlayHeader

RSPQ_BeginSavedState
	.align 4
S_Y:		.half 0,0,0,0,0,0,0,0           # ultimo valor das 4 reflexoes
S_W:		.half 0,0,0,0,0,0,0,0           # ultima saida do eco (E, D)
RSPQ_EndSavedState

	.bss
	.align 4
PAR:		.ds.b 128
EL:		.ds.b 128
ER:		.ds.b 128
DL:		.ds.b 128
DR:		.ds.b 128
INL:		.ds.b 64
INR:		.ds.b 64
UPL:		.ds.b 128
UPR:		.ds.b 128
OUT:		.ds.b 256
	.align 4
BUF:		.ds.b 1536                      # 16 leituras + 8 escritas do anel, 32 amostras cada

#define P_E     (%lo(PAR)+0x00)
#define P_D     (%lo(PAR)+0x04)
#define P_OUT   (%lo(PAR)+0x08)
#define P_RING  (%lo(PAR)+0x0C)
#define P_SIZE  (%lo(PAR)+0x10)
#define P_CUR   (%lo(PAR)+0x14)
#define P_NSEG  (%lo(PAR)+0x18)
#define P_ON    (%lo(PAR)+0x1C)
#define P_K0    (%lo(PAR)+0x20)          /* iir, wall, vLIN, vRIN, c1..c4 */
#define P_K1    (%lo(PAR)+0x30)          /* ap1, ap2, vLOUT, vROUT */
#define P_OFF   (%lo(PAR)+0x40)          /* 24 deslocamentos em unidades de 8 bytes */

#define vK0 $v01
#define vK1 $v02

	.text

	# anel: s0 = funcao (DMAIn ou DMAOut), s5 = indice da linha. Usa s6, s7, s8
.macro RING_FN nome dma
\nome:
	move s8, ra
	sll t2, s5, 1
	lhu t3, P_OFF (t2)
	lw t4, P_CUR (zero)
	lw t5, P_SIZE (zero)
	sll t3, t3, 3
	add t3, t3, t4
	slt t4, t3, t5
	bnez t4, 1f
	sll s4, s5, 6
	sub t3, t3, t5
1:	addiu s4, s4, %lo(BUF)
	lw s0, P_RING (zero)
	sub s6, t5, t3                 # ate o fim do anel
	slti t6, s6, 64
	beqz t6, 2f
	add s0, s0, t3
	move s7, s4                    # dividido em dois
	jal \dma
	addiu t0, s6, -1
	lw s0, P_RING (zero)
	add s4, s7, s6
	li t0, 63
	jal \dma
	sub t0, t0, s6
	jr s8
	nop
2:	jal \dma
	li t0, DMA_SIZE(64, 1)
	jr s8
	nop
.endm
	RING_FN ring_in DMAIn
	RING_FN ring_out DMAOut

	# meia taxa: t4 = origem (64), t5 = destino (32)
rv_meia:
	li t7, 32
1:	lh t0, 0(t4)
	lh t1, 2(t4)
	addiu t4, t4, 4
	addiu t7, t7, -1
	add t0, t0, t1
	sra t0, t0, 1
	sh t0, 0(t5)
	bnez t7, 1b
	addiu t5, t5, 2
	jr ra
	nop

	# taxa cheia: t4 = origem (32), t5 = destino (64), t2 = ultima amostra (devolve a nova)
rv_cheia:
	li t7, 32
1:	lh t0, 0(t4)
	addiu t4, t4, 2
	add t1, t0, t2
	sra t1, t1, 1
	sh t1, 0(t5)
	sh t0, 2(t5)
	move t2, t0
	addiu t7, t7, -1
	bnez t7, 1b
	addiu t5, t5, 4
	jr ra
	nop

	# traz L e R de um acumulador: t9 = endereco (0 = nenhum), s4 = destino
rv_acc:
	move s8, ra
	beqz t9, 1f
	move s7, s4
	move s6, t9
	move s0, t9
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
	addiu s0, s6, 2048
	addiu s4, s7, 128
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
	jr s8
	nop
1:	li t0, 16
2:	sqv $v00, 0, 0,s4
	addiu t0, t0, -1
	bnez t0, 2b
	addiu s4, s4, 16
	jr s8
	nop

RevCmd_Mix:
	move s0, a1
	li s4, %lo(PAR)
	jal DMAIn
	li t0, DMA_SIZE(128, 1)
	li t0, P_K0
	lqv vK0, 0, 0,t0
	li t0, P_K1
	lqv vK1, 0, 0,t0
rv_seg:
	lw t9, P_E (zero)
	jal rv_acc
	li s4, %lo(EL)
	lw t9, P_D (zero)
	jal rv_acc
	li s4, %lo(DL)
	li t0, %lo(UPL)
	li t1, 16
1:	sqv $v00, 0, 0,t0
	addiu t1, t1, -1
	bnez t1, 1b
	addiu t0, t0, 16
	lw t0, P_ON (zero)
	beqz t0, rv_soma
	nop

	li t4, %lo(EL)
	jal rv_meia
	li t5, %lo(INL)
	li t4, %lo(ER)
	jal rv_meia
	li t5, %lo(INR)

	li s5, 0
1:	jal ring_in
	nop
	addiu s5, s5, 1
	slti t0, s5, 16
	bnez t0, 1b
	nop

	# x = entrada * vIN + leitura * vWALL (4 reflexoes: E, D, E cruzado, D cruzado)
	li t0, %lo(INL)
	li t1, %lo(BUF)
	li t2, 4
1:	lqv $v03, 0, 0x00,t0
	lqv $v04, 0, 0x40,t0
	lqv $v05, 0, 0x00,t1
	lqv $v06, 0, 0x40,t1
	lqv $v07, 0, 0x80,t1
	lqv $v08, 0, 0xC0,t1
	vmulf $v03, $v03, vK0.e2
	vmulf $v04, $v04, vK0.e3
	vmulf $v05, $v05, vK0.e1
	vmulf $v06, $v06, vK0.e1
	vmulf $v07, $v07, vK0.e1
	vmulf $v08, $v08, vK0.e1
	vadd $v05, $v05, $v03
	vadd $v06, $v06, $v04
	vadd $v07, $v07, $v03
	vadd $v08, $v08, $v04
	sqv $v05, 0, 0x00,t1
	sqv $v06, 0, 0x40,t1
	sqv $v07, 0, 0x80,t1
	sqv $v08, 0, 0xC0,t1
	addiu t0, t0, 16
	addiu t2, t2, -1
	bnez t2, 1b
	addiu t1, t1, 16

	# y = y + (x - y) * vIIR, amostra a amostra, as 4 reflexoes em paralelo
	li t0, %lo(S_Y)
	lqv $v09, 0, 0,t0
	li t1, %lo(BUF)
	li t2, %lo(BUF)+0x80
	li t3, %lo(BUF)+0x400
	li t4, %lo(BUF)+0x480
	li t5, 32
1:	lsv $v10, 0, 0,t1
	lsv $v10, 2, 0x40,t1
	lsv $v10, 4, 0,t2
	lsv $v10, 6, 0x40,t2
	addiu t1, t1, 2
	addiu t2, t2, 2
	vsub $v10, $v10, $v09
	addiu t5, t5, -1
	vmulf $v10, $v10, vK0.e0
	vadd $v09, $v09, $v10
	ssv $v09, 0, 0,t3
	ssv $v09, 2, 0x40,t3
	ssv $v09, 4, 0,t4
	ssv $v09, 6, 0x40,t4
	addiu t3, t3, 2
	bnez t5, 1b
	addiu t4, t4, 2
	sqv $v09, 0, 0,t0

	# pentes e passa-tudo. t1 = lado E (linhas 4..7, 12, 14 -> 20, 22), t2 = lado D (8..11, 13, 15 -> 21, 23)
	li t1, %lo(BUF)+4*64
	li t2, %lo(BUF)+12*64
	li t3, %lo(BUF)+20*64
	li t4, %lo(INL)
	jal rv_lado
	vor $v20, $v00, vK1.e2
	li t1, %lo(BUF)+8*64
	li t2, %lo(BUF)+13*64
	li t3, %lo(BUF)+21*64
	li t4, %lo(INR)
	jal rv_lado
	vor $v20, $v00, vK1.e3

	# as reflexoes E/D ficam no fim do anel e podem encostar nas cruzadas (inicio): no PSX elas gravam por ultimo, entao aqui tambem
	li s5, 18
1:	jal ring_out
	nop
	addiu s5, s5, 1
	slti t0, s5, 24
	bnez t0, 1b
	nop
	jal ring_out
	li s5, 16
	jal ring_out
	li s5, 17
	lw t0, P_CUR (zero)
	lw t1, P_SIZE (zero)
	addiu t0, t0, 64
	slt t2, t0, t1
	bnez t2, 1f
	nop
	sub t0, t0, t1
1:	sw t0, P_CUR (zero)

	li t4, %lo(INL)
	li t5, %lo(UPL)
	jal rv_cheia
	lh t2, %lo(S_W)+0 (zero)
	sh t2, %lo(S_W)+0 (zero)
	li t4, %lo(INR)
	li t5, %lo(UPR)
	jal rv_cheia
	lh t2, %lo(S_W)+2 (zero)
	sh t2, %lo(S_W)+2 (zero)

rv_soma:
	li t0, %lo(EL)                  # EL,ER + DL,DR + UPL,UPR
	li t1, %lo(DL)
	li t2, %lo(UPL)
	li t3, 16
1:	lqv $v03, 0, 0,t0
	lqv $v04, 0, 0,t1
	lqv $v05, 0, 0,t2
	addiu t1, t1, 16
	addiu t2, t2, 16
	vadd $v03, $v03, $v04
	addiu t3, t3, -1
	vadd $v03, $v03, $v05
	sqv $v03, 0, 0,t0
	bnez t3, 1b
	addiu t0, t0, 16
	li t4, %lo(EL)
	li t5, %lo(ER)
	li t6, %lo(OUT)
	li t7, 64
1:	lh t0, 0(t4)
	lh t1, 0(t5)
	addiu t4, t4, 2
	addiu t5, t5, 2
	sh t0, 0(t6)
	sh t1, 2(t6)
	addiu t7, t7, -1
	bnez t7, 1b
	addiu t6, t6, 4
	lw s0, P_OUT (zero)
	li s4, %lo(OUT)
	jal DMAOut
	li t0, DMA_SIZE(256, 1)
	lw t0, P_OUT (zero)
	addiu t0, t0, 256
	sw t0, P_OUT (zero)
	lw t0, P_E (zero)
	beqz t0, 1f
	addiu t0, t0, 128
	sw t0, P_E (zero)
1:	lw t0, P_D (zero)
	beqz t0, 1f
	addiu t0, t0, 128
	sw t0, P_D (zero)
1:	lw t0, P_NSEG (zero)
	addiu t0, t0, -1
	bnez t0, rv_seg
	sw t0, P_NSEG (zero)
	j RSPQ_Loop
	nop

	# um lado: t1 = pentes (4 linhas), t2 = leituras dos passa-tudo (linhas +0 e +2), t3 = escritas (+0 e +2), t4 = saida (32), v20 = volume do eco
rv_lado:
	li t5, 4
1:	lqv $v03, 0, 0x00,t1
	lqv $v04, 0, 0x40,t1
	lqv $v05, 0, 0x80,t1
	lqv $v06, 0, 0xC0,t1
	lqv $v07, 0, 0x00,t2
	lqv $v08, 0, 0x80,t2
	vmulf $v10, $v03, vK0.e4
	vmacf $v10, $v04, vK0.e5
	vmacf $v10, $v05, vK0.e6
	vmacf $v10, $v06, vK0.e7
	vmulf $v11, $v07, vK1.e0
	vsub $v10, $v10, $v11
	sqv $v10, 0, 0x00,t3
	vmulf $v10, $v10, vK1.e0
	vadd $v10, $v10, $v07
	vmulf $v11, $v08, vK1.e1
	vsub $v10, $v10, $v11
	sqv $v10, 0, 0x80,t3
	vmulf $v10, $v10, vK1.e1
	vadd $v10, $v10, $v08
	vmulf $v10, $v10, $v20
	sqv $v10, 0, 0,t4
	addiu t1, t1, 16
	addiu t2, t2, 16
	addiu t3, t3, 16
	addiu t5, t5, -1
	bnez t5, 1b
	addiu t4, t4, 16
	jr ra
	nop
