/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (c) 2026 Julian Chu */
/* eshine-rtos EL1 向量与切换器(第十六站)。
 *
 * 统一任务帧(272B,帧顶=elr 槽):
 *   [elr][psr][x0 槽(带 8B hole)][x1,x2]…[x29,x30]
 * 帧自描述:elr 即续跑点——IRQ 抢占帧回被打断处,让出帧回
 * rt_switch_to 的 .Lcoop_ret,首启动帧回 rt_trampoline。续跑只有
 * 一条路:.Lpop(装 elr/psr + 弹 31 寄存器 + eret)。C 只做选择
 * (rt_irq_dispatch / rt_sched),asm 做簿记(旧->sp = 帧顶;
 * rt_cur = 新;sp = 新帧顶)。 */
.macro VENTRY target
    .align 7
    b       \target
.endm

.section .vectors, "ax"
.align 11
.global guest_vectors
guest_vectors:
    /* Current EL, SP_EL0 */
    VENTRY guest_sync_sp0
    VENTRY guest_irq_sp0             /* 站68F:SPSel=0 语境改道 */
    VENTRY guest_park               /* fiq */
    VENTRY guest_park               /* serror */
    /* Current EL, SP_ELx(常驻组) */
    VENTRY guest_sync               /* 站19C:FPEN 陷阱(EC 0x07)入此 */
    VENTRY guest_irq
    VENTRY guest_park
    VENTRY guest_park
    /* Lower EL AArch64:站二十八 EL0 用户任务(sync=SVC+EL0 缺页,
     * irq=tick/RX 抢占);fiq/serror 与 AArch32 维持终态 park */
    VENTRY guest_el0_sync
    VENTRY guest_el0_irq
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park
    VENTRY guest_park

guest_park:
    /* 站28 落点加固:宿主泵停泊双重推进陈疾可能以 +8 复活,
     * +4/+8 皆须落受控指令(wfi+8 曾直落 guest_irq 体=无异常
     * 而行压栈序列,nop 垫使 +8 滑回本环) */
    wfi
    nop
    b       guest_park

/* 压 31 寄存器(不含 elr/psr——由各入口自定)。推序与 guest/vec.S
 * 同律,故帧内偏移与 RT_FRAME_POP_REGS 严格镜像。 */
.macro RT_PUSH_GPRS
    stp     x29, x30, [sp, #-16]!
    stp     x27, x28, [sp, #-16]!
    stp     x25, x26, [sp, #-16]!
    stp     x23, x24, [sp, #-16]!
    stp     x21, x22, [sp, #-16]!
    stp     x19, x20, [sp, #-16]!
    stp     x17, x18, [sp, #-16]!
    stp     x15, x16, [sp, #-16]!
    stp     x13, x14, [sp, #-16]!
    stp     x11, x12, [sp, #-16]!
    stp     x9,  x10, [sp, #-16]!
    stp     x7,  x8,  [sp, #-16]!
    stp     x5,  x6,  [sp, #-16]!
    stp     x3,  x4,  [sp, #-16]!
    stp     x1,  x2,  [sp, #-16]!
    str     x0,  [sp, #-16]!
.endm

.macro RT_POP_GPRS
    ldr     x0,  [sp], #16
    ldp     x1,  x2,  [sp], #16
    ldp     x3,  x4,  [sp], #16
    ldp     x5,  x6,  [sp], #16
    ldp     x7,  x8,  [sp], #16
    ldp     x9,  x10, [sp], #16
    ldp     x11, x12, [sp], #16
    ldp     x13, x14, [sp], #16
    ldp     x15, x16, [sp], #16
    ldp     x17, x18, [sp], #16
    ldp     x19, x20, [sp], #16
    ldp     x21, x22, [sp], #16
    ldp     x23, x24, [sp], #16
    ldp     x25, x26, [sp], #16
    ldp     x27, x28, [sp], #16
    ldp     x29, x30, [sp], #16
.endm

/* 簿记:x0=新任务(C 已选好);保存旧任务帧顶,切 sp 与 rt_cur。
 * SP 不能直访内存,经 x3 中转。
 * 站19C:per-task FP lazy 化——q 阵列存取撤出(站十八C 的全量搬运退役),
 * 改 FPEN 拨杆:新任务==fp_owner 才开,否则关(首条 FP 指令陷阱
 * EC 0x07 走 guest_sync 由 rt_sync_fault 轮转持有权)。非 FP 任务
 * 零帧税;FP 现场驻留硬件,只在持有权轮转时动帧。
 * 切换计数入 rt_fp_stat(fpstat 判据 M<<N 的分母)。
 * 帧已压栈,x9-x12 作临时自由可用;fp_owner/rt_fp_stat 符号契约在
 * rt_fp.c(q[]/fpcr 偏移 = rtos.h 断言,与 asm 无关后契约只在 C)。
 * 站二十:三符号转 per-CPU 数组(rt_cur_arr/rt_fp_owner_arr/
 * rt_fp_stat_arr),TPIDR_EL1 = 本核号(引导/次核入口各写一次)做
 * 索引;x9 全程驻核号。stat 是 u32 数组,索引步长 4。 */
.equ RT_FPEN_MASK, 0x300000
.macro RT_SWITCH_BOOKKEEP
    mrs     x9, tpidr_el1          /* x9 = 本核号(全程驻留) */
    ldr     x1, =rt_cur_arr
    ldr     x2, [x1, x9, lsl #3]   /* x2 = 旧任务(本核 cur) */
    mov     x3, sp
    /* 站68C:簿记域检——将存入 old->sp 的值(x3)必须落在 old 的
     * 内核栈域 [ksp-4096, ksp)。越域=交叉存/蹦床帧实锤,走
     * .Lbk_viol 桩换引导栈调 C 打印器(x4=adr 取本展开点,三展开
     * 各唯一)。x4/x11/x12 帧已压栈皆死寄存器;ksp=0(idle 伪任务
     * 未设)放行。 */
    ldr     x11, [x2, #RT_KSTK_OFF]
    cbz     x11, 9f
    sub     x12, x11, #4096
    cmp     x3, x12
    adr     x4, 9f
    b.lo    .Lbk_viol
    cmp     x3, x11
    b.hs    .Lbk_viol
9:  str     x3, [x2]               /* 旧->sp = 帧顶(sp 偏移 0 契约) */
    /* 站35:TPIDR_EL0 随任务走(用户 TLS 契约,musl 主线程自写、
     * pthread 线程=clone SETTLS 初值;EL1 可读写 EL0 寄存器)。
     * 存还配对同帧手术纪律:@736 亦在 272B 帧外,不清点即失明。 */
    mrs     x3, tpidr_el0
    str     x3, [x2, #736]
    ldr     x1, =rt_fp_owner_arr
    ldr     x10, [x1, x9, lsl #3]  /* x10 = 本核 fp_owner(每核各持
                                      * 各的 FP 硬件,站二十) */
    ldr     x1, =rt_fp_stat_arr
    ldr     w12, [x1, x9, lsl #2]
    add     w12, w12, #1
    str     w12, [x1, x9, lsl #2]  /* rt_fp_stat++(per-CPU 槽,双核
                                      * RMW 互踩根除;u32:64 位会踩邻) */
    mrs     x12, cpacr_el1
    cmp     x0, x10                /* 新任务==持有者? */
    b.eq    1f
    bic     x12, x12, #RT_FPEN_MASK
    msr     cpacr_el1, x12         /* 非持权者:FPEN=0,FP 指令入陷阱 */
    b       2f
1:  orr     x12, x12, #RT_FPEN_MASK
    msr     cpacr_el1, x12         /* 持权者回场:FPEN=1,现场原封 */
2:
    ldr     x1, =rt_cur_arr
    str     x0, [x1, x9, lsl #3]   /* rt_cur = 新(本核槽) */
    ldr     x3, [x0]
    /* 站68C-3 臂点域检:next->sp 须落 next 的内核栈域 [ksp-4096,
     * ksp)。已毒 sp 的复活=.Lpop 把蹦床上陈旧 272B 旧 IRQ 帧当任
     * 务帧消费=幽灵执行(实测 elr=rt_sched wfi nop、psr=EL1t、SP=
     * 蹦床帧,与复合帧解剖标本同形)。门口拦截:违者不放行——首
     * 次毒化的受害者与时间戳当场钉住,幽灵不跑毒不再自我复制。
     * x4/x11/x12 帧后恒死;ksp=0(内核任务)放行同保存面。 */
    ldr     x11, [x0, #RT_KSTK_OFF]
    cbz     x11, 7f
    sub     x12, x11, #4096
    cmp     x3, x12
    adr     x4, 7f
    b.lo    .Lbk_viol_arm
    cmp     x3, x11
    b.hs    .Lbk_viol_arm
7:  mov     sp, x3                 /* sp = 新帧顶 */
    ldr     x3, [x0, #736]
    msr     tpidr_el0, x3
    /* 站29:地址空间切换点(调度器内联页表切换)。任务
     * ttbr(asid<<48|L0;@696 契约)每切换必装:ASID 标签保 TLB 存活,
     * 免逐切换冲刷;0=内核 PGD(EL0 永不上内核表——.user/mmap 槽
     * 在 mm0 置 0,物理隔离由 per-process 表承担)。x3 此处已死
     * (sp 已取走其值),复用免加 scratch。 */
    ldr     x3, [x0, #696]
    cbnz    x3, 3f
    ldr     x1, =rt_mm0_l0          /* 内核 PGD(双间接) */
    ldr     x3, [x1]
3:
    msr     ttbr0_el1, x3
    isb
.endm

/* 站68C-3:臂点违例包装(受害者=next,复用主桩全套现场捕获)。 */
.Lbk_viol_arm:
    mov     x2, x0                 /* old 语义改受害者(臂点语境) */
    b       .Lbk_viol

/* 站68C-6:usp 窗检违例包装(x5=毒 usp 承 x3;受害者=next)。 */
.Lbk_viol_usp:
    mov     x3, x5
    mov     x2, x0
    b       .Lbk_viol

/* 站68C-20:elr 窗检违例包装(x5=毒 elr 承 x3;受害者=next,x11=ksp)。 */
.Lbk_viol_elr:
    mov     x2, x0
    mov     x3, x5
    ldr     x11, [x0, #RT_KSTK_OFF]
    b       .Lbk_viol

/* 站68G(root-b 绊线,26.11-3w):RT_EL0_RET 侧毒 elr 桩(68C-20
 * 镜像,site 分址可辨)。RET 语境无 next 概念——受害者=rt_cur
 * (x2 承;x6 桩位承同值免"next"误读),毒 elr 先承 x3(x0 覆写
 * 前),x11=受害者 ksp,site 已由检查点 adr 装入 x4。 */
.Lbk_viol_elr_ret:
    mov     x3, x0                 /* x3 = 毒 elr(x0 检查点原值) */
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]  /* x2 = 受害者(rt_cur) */
    ldr     x11, [x2, #RT_KSTK_OFF]
    mov     x0, x2
    b       .Lbk_viol

/* 站68G(root-b 第四道,26.11-3w):协作压栈 x30 毒值桩。x30=毒值
 * (出生/消费两端同源:帧的 x30 槽),受害者=rt_cur,x11=ksp,
 * site 已由检查点 adr 装入 x4;x0=受害者自身(RET/入口语境无
 * 切换目标,桩位免误读)。 */
.Lbk_x30_coop:
    mov     x3, x30                /* x3 = 毒 x30 */
    /* 站68G-3 断案槽探针(判定前置版):sp=caller_sp 未压栈,
     * epilogue 读的 x30 保存槽=[sp-24],x29 槽=[sp-32];sp 现值同录。
     * 槽毒=帧被覆写;槽净而 x30 毒=epilogue sp 漂移。 */
    mov     x7, sp
    ldr     x5, [sp, #-8]          /* =[caller_sp-24] x30 保存槽 */
    ldr     x6, [sp, #-16]         /* =[caller_sp-32] x29 保存槽 */
    ldr     x10, =rt_x30_probe
    str     x5, [x10]
    str     x6, [x10, #8]
    str     x7, [x10, #16]
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    /* x0 保留=rt_switch_to 真入参(被切向的 next)——68G 第二轮:
     * 首轮桩把 x0 覆盖成 victim,"选谁"证据永失;true next 是
     * rt_cur 失同步与否的裁决面。 */
    b       .Lbk_viol

/* 站68G(消费端,26.11-3w):.Lcoop_ret 处毒 x30 桩(sp 已多 16B
 * 保存槽,与出生端分门)。x4=site 由检查点 adr 装入;x0 非切换
 * 语义,原样交桩(打印器对池外值有闸)。 */
.Lbk_x30_consume:
    mov     x3, x30
    ldr     x2, =rt_cur_arr
    mrs     x9, tpidr_el1
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    b       .Lbk_viol

/* 站68C:簿记域检违例桩(三展开点共用)。x2=old 任务,x3=毒 sp,
 * x11=ksp,x4=案发展开点,x0=next(簿记的切换目标)。当前 sp=毒值
 * (蹦床域)不可用,换引导栈调 C 打印器;noreturn(打印+park)。
 * 站68C-2 全现场捕获:x4-x7 承被中断上下文四元(elr/spsr/next/
 * sp_el1)——sp2[0]=SPSel 位+M[3:2]=特权级,直读"谁在 EL1SPSel=1
 * 且 SP_EL1=蹦床残值"这一原罪语境;elr 对 map 即函数名。 */
.Lbk_viol:
    mov     x9, x4                 /* site 先保(x9 帧后恒死) */
    /* 站68C-2 案发库:直读 sp_el1 在 EL1 落 UNDEF(EC=0,站28 冒烟
     * 定谳;用户实测 elr=0x40018794 现场复抓=桩自雷吞证据)——换
     * spsel 摆渡:x8 存原选择器,切 SP_EL1 库取值后原样归还。桩的
     * UNDEF 落 SP_ELx 槽(guest_sync)反向坐实:违例瞬间 SPSel=1,
     * 毒 sp 即 SP_EL1 蹦床帧,与域检违例全息自洽。 */
    mrs     x8, spsel              /* 原选择器 */
    msr     spsel, #1
    mov     x7, sp                 /* SP_EL1 现值 */
    msr     spsel, #0
    mov     x10, sp                /* 站68C-5c:SP_EL0 现值(第二 ferry) */
    msr     spsel, x8              /* 原样归还 */
    mrs     x5, spsr_el1           /* 被中断 PSTATE */
    mov     x6, x0                 /* next=切换目标(先于 x0 覆写) */
    mov     x1, x3                 /* 毒 sp */
    mov     x0, x2                 /* old */
    mrs     x4, elr_el1            /* 被中断 PC */
    mov     x3, x9                 /* site */
    mov     x2, x11                /* ksp */
    ldr     x12, =__stack_top
    mov     sp, x12
    stp     x10, x8, [sp, #-16]!   /* 第9/10参:SP_EL0+SPSel(栈参) */
    bl      rt_bookkeep_violation

/* 站68F:Current EL SP_EL0 槽专用 IRQ 入口(幽灵出生链封口)。
 * 槽位即语境铁证:取此槽=异常时 EL1 SPSel=0=EL0 异常处理中
 * (RT_EL0_ENTER 渡 SP_EL0 库=任务内核 C 栈,站28 契约)的嵌套
 * tick/RX。硬件入场强制 SPSel=1:帧若压彼处=压 SP_EL1=蹦床顶
 * (32B/核槽)——272B 帧踩蹦床邻域,bookkeep 把蹦床址存进
 * old->sp=毒 sp 注入(68C-7 出生直捕三证:psr=EL1t/帧落蹦床窗/
 * 寄存器=as_copy 活现场);复活经 .Lel1 eret EL1t 而 SP_EL0 库
 * 驻他人残留=幽灵以别任务 usp 当活栈跑内核 C,自复制同址跨靴恒
 * 定(68C 全系捕获的出生面)。修法=改道:渡回 SP_EL0 库=被中断
 * 任务自己的内核 C 栈,帧满嵌套任务栈域,bookkeep 存值在域
 * (门检恒绿),同任务返程弹栈推进即自然回位。渡口一步无窗:
 * 异常入口 DAIF 全掩;x9-x12 未压先动=自由 scratch。复活面=
 * .Lel1 站68F 库还(帧顶预还 SP_EL0 库),两件配对成套。 */
guest_irq_sp0:
    msr     spsel, #0
    b       guest_irq

guest_irq:
    RT_PUSH_GPRS
    /* 站68C-7:SPx 入口蹦床窗检(幽灵出生现场直捕)。帧压毕(x9-x12
     * 已存可自由用),若活跃 sp 落蹦床窗 [tramp-512, tramp+NCPU*32
     * +512)即:本 IRQ 正把 272B 帧压上蹦床=出生瞬间,elr/spsr=谁在
     * EL1h 拿蹦床当栈(种子身份)。走主桩全套现场捕获,site 分址。 */
    mrs     x9, spsel
    cbz     x9, 4f
    mov     x10, sp
    ldr     x11, =rt_el0_tramp
    sub     x12, x11, #512
    cmp     x10, x12
    b.lo    4f
    add     x12, x11, #576         /* tramp+2*32+512(NCPU=2) */
    cmp     x10, x12
    b.hs    4f
    mrs     x9, tpidr_el1          /* 核号(x9 前承 spsel=1) */
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]   /* rt_cur=被中断语境所属任务 */
    ldr     x11, [x2, #RT_KSTK_OFF] /* 桩协议:x11=ksp */
    mov     x3, x10                /* 桩协议:毒 sp=现活跃栈(蹦床帧) */
    adr     x4, 4f
    b       .Lbk_viol
4:
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    bl      rt_irq_dispatch        /* x0:0=续跑原任务,否则新任务指针 */
    cbz     x0, .Lpop_same
    RT_SWITCH_BOOKKEEP
    b       .Lpop
.Lpop_same:
    add     sp, sp, #16             /* 丢本帧 elr/psr(硬件里的还是原值) */
    b       .Lregs
.Lpop:
    /* 站二十八:x5/x6 承 elr/psr(吞了 x0=新任务指针就取不到 usp);
     * psr[3:2] 分流目标特权级,双库不变量在此归位:
     *   EL0 目标:usp→sp_el0,弹栈改经 SP_EL0 库(task->sp 同址,
     *     两语境通用),SP_EL1:=本核蹦床顶——eret→EL0 的硬约定
     *     (下次 EL0 异常入口硬件 sp=SP_EL1,stp 必落 32B 蹦床域)
     *   EL1h 目标:eret 后 SPSel=1、sp=SP_EL1 必须是任务自己栈。
     *     SPSel=1 语境(站16-27 原路径)簿记 mov sp 已写对,零改动;
     *     SPSel=0 语境(自 EL0 异常处理切来)须换库补写。
     * 事实基准:本 RTOS 全帧契约 EL1h(psr=5/0x3C5 三处铁证,
     * 站16 帧自铸即此),EL1h 任务的活栈驻 SP_EL1——蹦床与它
     * 同库不同值,故凡离开 EL0 必重臂、凡回 EL1h 必归还。 */
    ldp     x5, x6, [sp], #16       /* 目标帧 elr/psr */
    /* 站68C-20:复活帧 elr 窗检——毒帧内容门(域检只验 sp 落栈域,
     * 毒 sp 在域内时(槽复用+A5 重填后的僵尸帧消费,fpsmp 实测
     * elr=0xa5a5…/ipidemo elr=0x1 两脸)内容全毒而域检恒绿。复活
     * 目标必在 [0x40000000,0x80000000):内核镜像(EL1 帧:coop/
     * 抢占/首帧 rt_trampoline)或用户窗(EL0 帧含 sigreturn/handler
     * 入口);首帧 x30=0 亦合法。违例=毒帧消费当场,受害者=next
     * 全息。x4/x11/x12 弹后恒死;psr 未消费先用作 scratch。 */
    movz    x11, #0x4000, lsl #16
    cmp     x5, x11
    adr     x4, 16f
    b.lo    .Lbk_viol_elr
    movz    x12, #0x8000, lsl #16
    cmp     x5, x12
    b.hs    .Lbk_viol_elr
16:
    msr     elr_el1, x5
    msr     spsr_el1, x6
    tst     x6, #0xc
    bne     .Lel1
    /* EL0 目标:usp/蹦床顶先藏进已消费的 elr/psr 槽([sp-16/-8]),
     * 弹完 31 寄存器后无 scratch,自藏点取回再整库——EL0 的 sp=
     * SP_EL0 寄存器,必须弹栈之后置 usp(曾先置 usp 再借 sp 弹栈,
     * SP_EL0 被帧顶覆写,壳以内核栈入场,首压栈即越权→诚实终态,
     * 冒烟定谳);SP_EL1 同刻复位蹦床(eret→EL0 不变量) */
    ldr     x5, [x0, #672]          /* task->usp(偏移断言在 rtos.h) */
    /* 站68C-6:EL0 复活的 usp 窗检——usp 须落用户窗 [0x40200000,
     * 0x80000000)。毒 usp(0/内核窗/蹦床)经下方 mov sp,x5 即以
     * 毒栈入 EL0,后续一切压栈落毒区=幽灵链种子(实测幽灵 SP_EL1
     * =蹦床残值+SP_EL0=冻结处理器栈,壳 sp/usp 字段全净,字段毒
     * 化路径全排除后唯一幸存口)。违例 x3:=x5 复用臂点桩,site=
     * adr 本点与保存/臂点分址可辨。x4/x11/x12 帧后恒死。 */
    movz    x11, #0x4020, lsl #16
    cmp     x5, x11
    adr     x4, 6f
    b.lo    .Lbk_viol_usp
    movz    x12, #0x8000, lsl #16
    cmp     x5, x12
    b.hs    .Lbk_viol_usp
6:
    mrs     x6, tpidr_el1
    ldr     x7, =rt_el0_tramp       /* 32B/核:lsl #5 索引 */
    add     x7, x7, x6, lsl #5
    add     x7, x7, #32
    /* 站68C-11:.Lpop 蹦床臂复核(68C-10 同律)——x7 须恰=tramp+
     * tpidr_now*32+32。错核臂(实测 core0 语境被臂 core1 蹦床顶
     * 0x40189000=幽灵链出生)违例走主桩双值同帧。x9/x10 pops 前
     * 恒死。 */
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x7, x10
    b.eq    13f
    mov     x3, x7
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 13f
    b       .Lbk_viol
13:
    str     x5, [sp, #-16]          /* usp → 旧 elr 槽 */
    str     x7, [sp, #-8]           /* 蹦床顶 → 旧 psr 槽 */
    RT_POP_GPRS                     /* +256:此后 sp=帧基+256 */
    sub     sp, sp, #272            /* 移回帧基-16(藏点;弹后无人用 sp) */
    ldr     x5, [sp]                /* 取回 usp */
    ldr     x6, [sp, #8]            /* 取回蹦床顶 */
    msr     spsel, #0               /* 归 SP_EL0 库:mov sp 即写用户栈
                                     * (banked SP 直访 EL1 UNDEF,冒烟定谳) */
    mov     sp, x5                  /* EL0 的 sp=usp */
    msr     spsel, #1
    mov     sp, x6                  /* SP_EL1 := 蹦床顶 */
    msr     spsel, #0               /* sp 回 SP_EL0=usp(eret 面) */
    eret
.Lel1:
    mrs     x5, spsel
    cbnz    x5, .Lel1_t            /* SPSel=1:簿记 mov sp 已写 SP_EL1,
                                     * .Lpop 顶 ldp 亦已推进本库 */
    /* SPSel=0 语境(自 EL0 异常处理链切来):.Lpop 顶 ldp 已把当前库
     * (SP_EL0)推到 task->sp+16 = GPR 块基(bank 无关)。弹栈必须在
     * 目标的 SP_EL1 库就地进行:换库前抓现值,换库后原地弹到底——
     * 弹栈的推进即归 SP_EL1,eret 后 EL1h 的 sp=task->sp+272 全量
     * 回卷。曾以帧基 [x0] 归位后切回 SP_EL0 库弹:推进全记在
     * SP_EL0,eret 后 SP_EL1 仍是未弹旧顶——每轮自 EL0 语境向
     * EL1h 派发净漏 272B,idle 引导栈 ~20 周期踩穿(8KB),tick 帧
     * (272B)落进 .bss tp[] 软定时器表,"回复在而 tick 冻结"全案
     * 即此(站28 vtimer 专站:gdb 棘轮直方图+差分三采样定谳)。
     * 修正版曾漏 +16(帧基 ≠ GPR 块基):弹栈整体左移一字,寄存器
     * 全串位,heartbeat elr=0x0 IABT 即时定谳——故用抓现值习语
     * (同 RT_EL0_RET mov x2,sp),消灭重载+补偏的重复记账 */
    mov     x5, sp                 /* GPR 块基 = task->sp+16(换库前) */
    /* 站68C-17:.Lel1 臂点窗检——x5(next->sp+16,簿记臂+.Lpop ldp
     * 推进)即将写入 SP_EL1;落蹦床窗=某任务 sp 字段=蹦床域=出生
     * 链源头,违例走臂点桩(受害者=next 当场点名)。x9/x10 帧
     * 未弹恒死;符号窗防构建漂移。 */
    ldr     x9, =rt_el0_tramp
    sub     x10, x9, #512
    cmp     x5, x10
    b.lo    15f
    add     x10, x9, #576
    cmp     x5, x10
    b.hs    15f
    mov     x3, x5
    ldr     x11, [x0, #RT_KSTK_OFF]
    adr     x4, 15f
    b       .Lbk_viol_arm
15:
    /* 站68F(库还):EL1t 目标复活时 eret 后 SPSel=0、活栈=SP_EL0
     * 库——弹栈若在 SP_EL1 库推进,SP_EL0 仍驻他人残留(实测=别
     * 任务 usp)=幽灵以用户栈跑内核 C 的第二脸。帧顶(GPR 块基
     * +256,恰=压帧前活 sp,续跑 ABI 栈自然回位)必预还 SP_EL0
     * 库。tst 判据=psr bit0:M=4(EL1t)=0/M=5(EL1h)=1(帧契约
     * 0x3c4/0x3c5,站28 铁证);x6=psr 已入 spsr_el1 消费,弹前作
     * scratch 恒死。EL1t 帧源=guest_irq_sp0 改道后的任务栈嵌套
     * 帧(站68F 出生链封口);EL1h 帧源=coop/EL1h 抢占,零改动。 */
    tst     x6, #1
    bne     .Lel1_swap
    add     x6, x5, #256           /* 帧顶=复活活栈 */
    mov     sp, x6                 /* 活库=SP_EL0:直写即还库 */
    msr     spsel, #1
    mov     sp, x5                 /* SP_EL1 := GPR 块基,换库弹 */
    b       .Lregs
.Lel1_swap:
    msr     spsel, #1
    mov     sp, x5                 /* SP_EL1 := GPR 块基,留在本库弹 */
    b       .Lregs
.Lel1_t:
    tst     x6, #1
    bne     .Lregs                /* EL1h:零改动原路径 */
    /* 站68F(库还)SPSel=1 语境同律:渡口写对岸 SP_EL0 库,活库
     * SP_EL1 弹栈不动。x5=spsel 残值已消费,scratch 自由。 */
    add     x6, sp, #256           /* 帧顶(活库 sp=GPR 块基) */
    msr     spsel, #0
    mov     sp, x6                 /* SP_EL0 := 帧顶(渡口对岸写) */
    msr     spsel, #1
.Lregs:
    /* 站68G-5(26.11-3w):恢复环——本入口所有 GPR 即将被 RT_POP_GPRS
     * 从帧覆写,scratch(x12-x19)零成本。记录每次 EL1h 恢复四元
     * (GPR 块基 sp / elr_el1 / spsr_el1 / 本核号),绊线打印器回放:
     * "恢复 sp 是否比被中断 sp 漂 16B"当场可判(本轮余环)。 */
    mrs     x12, elr_el1
    mrs     x13, spsr_el1
    mrs     x14, tpidr_el1
    mov     x15, sp
    ldr     x16, =rt_resume_ring
    ldr     x17, =rt_resume_ring_idx
    ldr     w18, [x17]
    add     w19, w18, #1
    str     w19, [x17]
    and     w18, w18, #63
    add     x16, x16, x18, lsl #5
    str     x15, [x16]
    str     x12, [x16, #8]
    str     x13, [x16, #16]
    str     x14, [x16, #24]
    RT_POP_GPRS
    eret

/* 系统调用在 SP_EL0 上用任务内核栈，异常入口暂切到 SP_EL1。 */
guest_sync_sp0:
    msr     spsel, #0
guest_sync:
    RT_PUSH_GPRS
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    bl      rt_sync_fault
    /* .ex_table fixup 直接更新 ELR_EL1，保留该返回地址。 */
    ldp     xzr, x1, [sp], #16
    msr     spsr_el1, x1
    b       .Lregs

/* 只为访问用户地址的指令登记 fixup，保留内核缓冲区故障的诊断。 */
.pushsection .text
.global rt_copy_from_user
rt_copy_from_user:
    cbz     x2, 2f
1:  ldtrb   w3, [x1]
    strb    w3, [x0], #1
    add     x1, x1, #1
    subs    x2, x2, #1
    b.ne    1b
2:  mov     x0, #0
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   1b, .Lcopy_efault
.popsection

.global rt_copy_to_user
rt_copy_to_user:
    cbz     x2, 3f
1:  ldrb    w3, [x1], #1
2:  sttrb   w3, [x0]
    add     x0, x0, #1
    subs    x2, x2, #1
    b.ne    1b
3:  mov     x0, #0
    ret
.Lcopy_efault:
    mov     x0, #-14                /* -ES_EFAULT */
    ret
.pushsection .ex_table, "a", %progbits
    .balign 8
    .quad   2b, .Lcopy_efault
.popsection
.popsection

/* ================= 站二十八:EL0 异常入口(lower-EL 槽) =================
 *
 * 硬件事实:EL0 异常进入 EL1 时 SPSel 强制置 1(sp=SP_EL1),而
 * SP_EL0 仍持用户栈。本 RTOS 帧契约是 EL1h(SPSel=1,活栈驻
 * SP_EL1——rt_frame_init psr=5/rt_switch_to orr#5/PSCI 0x3C5),
 * 但 EL0 异常入口的 SP_EL1 必须是蹦床(不变量由 .Lpop EL0 路径
 * 与 RT_EL0_RET 维护:凡 eret→EL0,SP_EL1:=本核蹦床顶)。
 * 归一舞蹈:三 scratch(x9-x11)先存 SP_EL1 蹦床(rt_cur 还没找着,
 * 系统里唯一可用寄存器域);找 rt_cur 存 task->usp;切 SPSel=0,
 * sp 由 SP_EL0(=用户栈)换 task->ksp 内核栈——SP_EL0 寄存器自此
 * 充 EL0 处理语境的帧库;RT_PUSH_GPRS 后把蹦床上的用户 x9/x10/x11
 * 回填帧槽(IRQ 语义要求恢复;SVC 本可豁免 caller-saved,统一走
 * 稳妥)并复位 SP_EL1 供下次。此后全套帧机器(阻塞/续跑/切换)
 * 零改动:
 * - SVC 处理中 rt_sched 阻塞 → rt_switch_to 在内核栈上压协作帧
 *   (老帧=用户上下文完整驻栈底)→ 醒来继续,eret 落回用户;
 * - EL0 IRQ + 切走:用户帧即 old->sp(elr=EL0 续跑点),.Lpop 的
 *   EL0 觉察恢复 usp——两路在既有 .Lpop/.Lcoop_ret 上闭环。 */
.equ RT_USTK_OFF, 672
.equ RT_KSTK_OFF, 680

.macro RT_EL0_ENTER
    stp     x9, x10, [sp, #-16]!   /* 蹦床域存 scratch(基址=tramp 顶) */
    str     x11, [sp, #-16]!
    mrs     x9, tpidr_el1
    ldr     x10, =rt_cur_arr
    ldr     x10, [x10, x9, lsl #3] /* x10 = rt_cur */
    msr     spsel, #0              /* 用户栈经当前库读:banked SP 直访
                                   * EL1 UNDEF(冒烟定谳,同 sp_el1 律) */
    mov     x11, sp
    str     x11, [x10, #RT_USTK_OFF]
    ldr     x11, [x10, #RT_KSTK_OFF]
    mov     sp, x11                /* 内核帧栈(kstack 顶) */
    RT_PUSH_GPRS                   /* x9/x10/x11 槽此刻是 scratch 值 */
    mrs     x0, elr_el1
    mrs     x1, spsr_el1
    stp     x0, x1, [sp, #-16]!
    /* 回填用户 x9/x10/x11(蹦床布局:+0=x11,+16=x9,+24=x10)。
     * 帧槽偏移(帧基=elr 槽):x0@+16 带 8B hole,x_i 紧排于
     * 24+8i——x9@+96/x10@+104/x11@+112(站28 冒烟定谳:曾按
     * 16B 步长错写 160/176/192,即 x19/x21/x23 槽,跨调用 ABI
     * 寄存器遭偷换) */
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    ldr     x11, [x10, #16]
    str     x11, [sp, #96]         /* 帧 x9 槽(24+8*9) */
    ldr     x11, [x10, #24]
    str     x11, [sp, #104]        /* 帧 x10 槽 */
    ldr     x11, [x10, #0]
    str     x11, [sp, #112]        /* 帧 x11 槽 */
    add     x11, x10, #32
    /* 复位 SP_EL1 经 spsel 换库:直写 msr sp_el1 在 EL1 落 UNDEF
     * (站 28 冒烟 -d int 定谳,EC=0);换库瞬间 sp 指向 SP_EL1 旧值,
     * mov sp 后即回 SPsel=0 内核栈帧,DAIF 已掩无中断窗 */
    msr     spsel, #1
    mov     sp, x11
    /* 站68C-10:蹦床臂复核——x11 须恰=tramp+tpidr_now*32+32。臂值
     * 与重读核号不符=ENTER 内 tpidr 变脸/计算源错(实测 core0 语境
     * SP_EL1 被臂到 core1 蹦床=幽灵链出生)。违例走主桩,双值同帧
     * 打印。x9-x11 帧后恒死。 */
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x11, x10
    b.eq    12f
    mov     x3, x11                 /* 桩协议:毒值=错臂的蹦床顶 */
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 12f
    b       .Lbk_viol
12:
    msr     spsel, #0
.endm

.macro RT_EL0_RET
    /* 站35 定谳续:本尾巴自 SVC 开中断语境(vec.S 站28 daifclr)
     * 抵达,弹栈机(elr/spsr 装库+级联+usp)全程裸奔——tick 落
     * 窗即嵌合帧(同 rt_switch_to 定谳,panic 三数 esr=0x96000006
     * elr=尾巴PC far=0x2a0 与无声楔两脸同根)。掩码与 eret 不冲:
     * eret 携帧 psr(用户 EL0t 开中断态)自动回开,fault 路本即
     * 硬件掩,重复掩为幂等 no-op。 */
    msr     daifset, #0xf
    ldp     x0, x1, [sp], #16      /* elr/psr(硬件现值覆写回帧语义) */
    /* 站68G(root-b 绊线,26.11-3w):本尾巴是全系统唯一无 elr 窗检
     * 的装帧 eret 路径(68C-20 只罩 .Lpop)——[37] 污染族的毒投递
     * (esr=0x21/0x86000004,elr=psr=0xa5a5..,落点 EL1h@0xa5a5,
     * -d int 全息实证)唯一逃窗通道即此。违例=毒帧消费的出生瞬间:
     * 受害者=rt_cur(本路径无 next 概念,桩协议 x2 承),毒 elr=x0
     * 承 x3,site 经 adr 分址(.Lpop 检查形镜像;合法 elr=用户窗
     * PC/sigreturn 面,x4/x11/x12 弹前死寄存器)。 */
    movz    x11, #0x4000, lsl #16
    cmp     x0, x11
    adr     x4, 68f
    b.lo    .Lbk_viol_elr_ret
    movz    x12, #0x8000, lsl #16
    cmp     x0, x12
    b.hs    .Lbk_viol_elr_ret
68:
    msr     elr_el1, x0
    msr     spsr_el1, x1
    /* 先抓 GPR 块地址(bank 无关):阻塞唤醒路径以 SPSel=1 抵此
     * (coop 帧 eret EL1h),SP_EL0 库驻陈旧 coop 顶——裸舞后弹栈
     * 曾弹出 C 语境寄存器(x20=0,strb 直落 far=0 定谳),故舞后
     * 须显式归还帧址;同任务路(SPSel=0)此归还为幂等 no-op */
    mov     x2, sp                  /* GPR 块 = 帧基+16 */
    mrs     x0, tpidr_el1
    ldr     x1, =rt_el0_tramp
    add     x1, x1, x0, lsl #5
    add     x1, x1, #32
    msr     spsel, #1
    mov     sp, x1                  /* SP_EL1 := 蹦床顶(不变量) */
    /* 站68C-11:RET 蹦床臂复核(68C-10/.Lpop 同律,x9/x10 pops 前
     * 恒死)——syscall 返回路径的错核臂在此现形。 */
    mrs     x9, tpidr_el1
    ldr     x10, =rt_el0_tramp
    add     x10, x10, x9, lsl #5
    add     x10, x10, #32
    cmp     x1, x10
    b.eq    14f
    mov     x3, x1
    ldr     x2, =rt_cur_arr
    ldr     x2, [x2, x9, lsl #3]
    ldr     x11, [x2, #RT_KSTK_OFF]
    adr     x4, 14f
    b       .Lbk_viol
14:
    msr     spsel, #0
    mov     sp, x2                  /* 弹栈归 GPR 块(两库同址) */
    RT_POP_GPRS
    mrs     x9, tpidr_el1
    ldr     x10, =rt_cur_arr
    ldr     x10, [x10, x9, lsl #3]
    ldr     x11, [x10, #RT_USTK_OFF]
    mov     sp, x11                /* user SP 归位:SPSel=0 下 mov 即写
                                     * SP_EL0(banked 直访 EL1 UNDEF) */
    eret
.endm

guest_el0_sync:
    RT_EL0_ENTER
    mrs     x0, esr_el1
    lsr     x0, x0, #26
    cmp     x0, #0x15              /* EC == SVC(AArch64)? */
    b.ne    1f
    /* 站28 vtimer 专站定谳:SVC 处理语境解锁 DAIF。阻塞系统调用
     * (read 之 block_rx、demo 之 sleep)会把本语境挂到空闲 wfi——
     * 硬件异常入口的全掩 DAIF 若不解除,泊位 pstate 即存成掩码:
     * 唤醒后 LR 注入的虚拟 tick 永递不进(PSTATE.I 拦),cval 冻结
     * → CARM-STALL 绊线停醒 = "回复在而 tick 冻结"(wake_retries
     * 实测 89576、psr=0x3c5、ctl ISTATUS=1 三证齐)。站16-27 任务
     * 语境恒非掩(EL1h 壳阻塞即此形),本行 = 该契约在 syscall
     * 边界的延续;dispatch 内阻塞/锁机器本按可抢占建成。 */
    msr     daifclr, #0xf
    mov     x0, sp
    bl      rt_syscall_dispatch    /* 返回值已写帧 x0 槽 */
    RT_EL0_RET
1:  mov     x0, sp
    bl      rt_el0_fault           /* 站29:翻译错经 rt_pfault 补页后
                                     * 正常返回(帧未动,原地重执行);
                                     * VMA 外/其余 FSC=诚实终态不归 */

    RT_EL0_RET

guest_el0_irq:
    RT_EL0_ENTER
    bl      rt_irq_dispatch        /* x0:0=续跑原任务,否则新任务指针 */
    cbz     x0, .Lel0_same
    RT_SWITCH_BOOKKEEP             /* 用户帧即 old->sp(elr=EL0 续跑点) */
    b       .Lpop
.Lel0_same:
    RT_EL0_RET

/* EL0 任务首帧:elr=entry 直达(psr=EL0t,DAIF 开),x0=arg;帧落
 * kstack(内核域);usp 初值=u栈顶。entry 不返回(exit 走 sys_hvc
 * 内核收尸)——x30 槽留零,若返回即落 0 取指=EL0 缺页→诚实终态面。 */
.global rt_frame_init_el0
rt_frame_init_el0:                 /* x0=task x1=kstack_top x2=ustack_top
                                     * x3=entry x4=arg */
    sub     x1, x1, #272
    str     x3, [x1, #0]            /* elr = entry */
    str     xzr, [x1, #8]           /* psr = EL0t */
    str     x4, [x1, #16]           /* x0 槽 = arg */
    str     x1, [x0]                /* task->sp = 内核帧顶 */
    str     x2, [x0, #RT_USTK_OFF]   /* usp */
    add     x1, x1, #272
    str     x1, [x0, #RT_KSTK_OFF]  /* ksp = kstack 顶 */
    ret

/* 主动切换(任务上下文):伪造同款帧,elr=.Lcoop_ret,psr=EL1h+当前
 * DAIF。x0(新任务指针)被 RT_PUSH_GPRS 存进 x0 槽,从 [sp+16] 回捞。 */
.global rt_switch_to
rt_switch_to:
    /* 站35 定谳(三数咬合):本函数经 rt_sched/rt_task_exit 在 SVC
     * 开中断语境(vec.S:342 站28 契约)被调——psr 伪造+簿记+弹栈
     * (.Lpop)全程裸奔。tick 落窗 = 嵌套 IRQ 存嵌合帧(.Lpop 顶
     * msr spsr_el1 已装新任务 EL0 态):不切换路径 eret 把执行流
     * 以 EL0 送回尾巴 PC(x0=刚弹出的新任务 x0;clone 子 x0=0)→
     * ldr [x0,#672]@EL0 → far=0x2a0 panic 脸;切换路径帧半消费
     * (sp=弹栈中途位)→ 弹垃圾→eret 野址→RUN 标记永失 = 无声
     * 楔(pt36 尸检帧像定谳)。站28 前 7 站无雷只因无同优先级 RR
     * 竞争者令 tick 真切走 mid-tail 任务——pt 4 线程首个命中。
     * 帧恢复机器必须不可重入(IRQ 尾巴本即硬件掩)。push 段可被
     * 抢占无害(帧完整+psr=EL1h 非嵌合,续跑即续推);掩码落在
     * push 之后、psr 伪造之前——x1 捕获在 push 后取帧槽无损。
     * 站28 契约不破:泊位 pstate 由 C 侧显式写帧,与此掩无涉;
     * .Lcoop_ret 续跑 eret 携 psr(掩前捕获)自动回开中断态。 */
    /* 站68G(root-b 第四道,26.11-3w):协作入口 x30 毒值绊线(出生
     * 点直捕)。判定前置到压栈之前:此刻 sp=caller_sp,epilogue
     * (ldp x29,x30,[sp],#32)读过的保存槽仍在 [sp-32]/[sp-24] 原位
     * (压栈的 x29/x28 槽会覆写同址),能分开二假说:
     *   槽[sp-24]=毒 → 序言保存后被覆写(帧重叠);
     *   槽净而 x30 毒 → epilogue 的 sp 错位(读了别处)。
     * x30 不被压栈改变;x12 未压栈先动=自由 scratch(本帧此后才
     * 推入 x12,值即被保存)。零误报前提:健康上下文不会出现恰
     * 为水位模式的 64 位常量。 */
    stp     x12, x13, [sp, #-16]!  /* 判定 scratch 保护:x12/x13 随后
                                    * 才被压帧(x29/x30 槽同址,弹回无误) */
    ldr     x12, =0xa5a5a5a5a5a5a5a5
    cmp     x30, x12
    adr     x4, 66f
    b.eq    .Lbk_x30_coop
    ldp     x12, x13, [sp], #16
66:
    RT_PUSH_GPRS
    ldr     x1, [sp, #16]           /* 入参2=调用前 DAIF(x1 帧槽;站69:
                                     * 拣选->切换窗由调用方全程屏,故不能
                                     * 再 mrs daif 现读——屏蔽态会把本
                                     * 任务续跑 psr 记成关中断) */
    and     x1, x1, #0x3c0          /* 保 DAIF 位 */
    mov     x3, #5
    orr     x1, x1, x3              /* M=0101 EL1h */
    msr     daifset, #0xf           /* 簿记+.Lpop 原子窗(见上定谳) */
    adr     x2, .Lcoop_ret
    stp     x2, x1, [sp, #-16]!     /* 帧顶 = 本任务续跑帧(elr 自描述) */
    ldr     x0, [sp, #16]           /* 回捞入参:新任务指针 */
    RT_SWITCH_BOOKKEEP
    b       .Lpop
.Lcoop_ret:
    /* 站68G(消费端绊线,26.11-3w):.Lpop 只检 elr 槽,GPR 弹栈
     * 无检——毒 x30 在这里即将引爆(ret)。x12/x13 全活,压栈
     * 保存后借用(违例走主桩,不恢复)。 */
    stp     x12, x13, [sp, #-16]!
    ldr     x12, =0xa5a5a5a5a5a5a5a5
    cmp     x30, x12
    adr     x4, 67f
    b.eq    .Lbk_x30_consume
    ldp     x12, x13, [sp], #16
    ret
67:

/* 新任务首帧伪造:帧同构,elr=rt_trampoline,x0=arg,x1=entry。
 * 其余槽位留给静态阵列的零值(x1 槽在 +32,x0 槽后带 8B hole)。 */
.global rt_frame_init
rt_frame_init:                      /* x0=task x1=stack_top x2=entry x3=arg */
    sub     x1, x1, #272
    adr     x4, rt_trampoline
    str     x4, [x1, #0]            /* elr */
    mov     x4, #5
    str     x4, [x1, #8]            /* psr:EL1h,DAIF 开 */
    str     x3, [x1, #16]           /* x0 槽 = arg */
    str     x2, [x1, #32]           /* x1 槽 = entry */
    str     x1, [x0]                /* task->sp = 帧顶 */
    /* 站68C-4:ksp=栈顶。内核任务 ksp 旧恒 0=域检 cbz 放行=隐形
     * 人(保存/臂点两道皆跳)——幽灵(已毒 sp 复活上蹦床跑 rt_sched
     * 死循环,实测 elr=wfi nop/双 bank=蹦床帧)出生即漏网。补设后
     * 全任务入域检:毒化写与已毒复活双面皆在门口。 */
    add     x1, x1, #272
    str     x1, [x0, #RT_KSTK_OFF] /* ksp = 栈顶 */
    ret

rt_trampoline:                      /* 帧里:x0=arg,x1=entry */
    blr     x1
    b       rt_task_exit            /* entry 返回即自杀切换,noreturn */

/* 站二十:次核引导入口(PSCI CPU_ON 落点,x0=context_id=核号)。
 * CPU_ON 帧置 pstate=0x3C5(EL1h+全掩+SPSel=0→SP_EL0),sp 由本处
 * 自配:RTOS 任务/引导语境恒驻 SP_EL0(帧契约),链接器 .cpu1stack
 * 一页只渡 secondary_main 引导段——首个 rt_sched 切走即换 idle1 帧。
 * TPIDR_EL1 登记 per-CPU 索引(簿记宏契约),此后只读。 */
.global rtos_secondary_entry
rtos_secondary_entry:
    msr     daifset, #0xf
    msr     tpidr_el1, x0
    ldr     x1, =guest_vectors      /* 站二十:次核 VBAR 自设——EL1 向量
                                     * 是 per-CPU 面,主核 start.S 的初
                                     * 设不经此核;不设则首个 tick 中断
                                     * 取指落基地址 0+槽偏移(Linux 次核
                                     * 自配是同律) */
    msr     vbar_el1, x1
    isb
    ldr     x1, =__cpu1_stack_top
    mov     sp, x1
    b       rtos_secondary_main
