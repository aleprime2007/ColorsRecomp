// Generated straight-line SDK/engine helper HLE wrappers.
// Each handler mirrors the corresponding statically recompiled guest
// function body with direct GX FIFO fast-path stores and one dispatch.

static bool colors_hle_lin_8036d640(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D640: lwz     r8, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ctx->gpr[8] = mem_read32(ctx, ea);
    }

    // 8036D644: rlwinm r3, r3, 1, 0, 30
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[3], 1u) & 0xFFFFFFFEu;
    }

    // 8036D648: lis     r4, -13311
    ctx->gpr[4] = ((u32)(s32)(-13311) << 16);

    // 8036D64C: li      r5, 97
    ctx->gpr[5] = (u32)(s32)(97);

    // 8036D650: stb     r5, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[5]);
    }

    // 8036D654: addi    r0, r3, 224
    ctx->gpr[0] = ctx->gpr[3] + (u32)(s32)(224);

    // 8036D658: rlwinm r7, r0, 24, 0, 7
    {
        ctx->gpr[7] = dolrecomp_rotl32(ctx->gpr[0], 24u) & 0xFF000000u;
    }

    // 8036D65C: rlwimi r7, r8, 8, 24, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[8], 8u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x000000FFu) | (rot & 0x000000FFu);
    }

    // 8036D660: addi    r0, r3, 225
    ctx->gpr[0] = ctx->gpr[3] + (u32)(s32)(225);

    // 8036D664: rlwimi r7, r8, 12, 12, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[8], 12u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x000FF000u) | (rot & 0x000FF000u);
    }

    // 8036D668: stw     r7, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[7]);
    }

    // 8036D66C: rlwinm r6, r0, 24, 0, 7
    {
        ctx->gpr[6] = dolrecomp_rotl32(ctx->gpr[0], 24u) & 0xFF000000u;
    }

    // 8036D670: lwz     r3, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036D674: stb     r5, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[5]);
    }

    // 8036D678: rlwimi r6, r8, 24, 24, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[8], 24u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x000000FFu) | (rot & 0x000000FFu);
    }

    // 8036D67C: rlwimi r6, r8, 28, 12, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[8], 28u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x000FF000u) | (rot & 0x000FF000u);
    }

    // 8036D680: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D684: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036D688: stb     r5, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[5]);
    }

    // 8036D68C: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036D690: stb     r5, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[5]);
    }

    // 8036D694: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036D698: sth     r0, 2(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036ee60(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036EE60: lis     r5, -13311
    ctx->gpr[5] = ((u32)(s32)(-13311) << 16);

    // 8036EE64: li      r0, 32
    ctx->gpr[0] = (u32)(s32)(32);

    // 8036EE68: stb     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036EE6C: rlwinm r6, r4, 2, 0, 29
    {
        ctx->gpr[6] = dolrecomp_rotl32(ctx->gpr[4], 2u) & 0xFFFFFFFCu;
    }

    // 8036EE70: li      r0, 11
    ctx->gpr[0] = (u32)(s32)(11);

    // 8036EE74: li      r4, 0
    ctx->gpr[4] = (u32)(s32)(0);

    // 8036EE78: rlwimi r4, r6, 0, 20, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[6], 0u);
        ctx->gpr[4] = (ctx->gpr[4] & ~0x00000FFFu) | (rot & 0x00000FFFu);
    }

    // 8036EE7C: rlwimi r4, r0, 12, 16, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 12u);
        ctx->gpr[4] = (ctx->gpr[4] & ~0x0000F000u) | (rot & 0x0000F000u);
    }

    // 8036EE80: rlwimi r4, r3, 16, 0, 15
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 16u);
        ctx->gpr[4] = (ctx->gpr[4] & ~0xFFFF0000u) | (rot & 0xFFFF0000u);
    }

    // 8036EE84: stw     r4, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

  ctx->downcount -= 11;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_803690e0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 803690E0: lwz     r5, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 803690E4: li      r0, 1
    ctx->gpr[0] = (u32)(s32)(1);

    // 803690E8: li      r3, 0
    ctx->gpr[3] = (u32)(s32)(0);

    // 803690EC: li      r4, 0
    ctx->gpr[4] = (u32)(s32)(0);

    // 803690F0: rlwimi r3, r0, 9, 21, 22
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 9u);
        ctx->gpr[3] = (ctx->gpr[3] & ~0x00000600u) | (rot & 0x00000600u);
    }

    // 803690F4: stw     r3, 20(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(20);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 803690F8: stw     r4, 24(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(24);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 803690FC: stb     r4, 1316(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(1316);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[4]);
    }

    // 80369100: stb     r4, 1317(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(1317);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[4]);
    }

    // 80369104: lwz     r0, 1532(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 80369108: ori     r0, r0, 0x0008
    ctx->gpr[0] = ctx->gpr[0] | 0x0008u;

    // 8036910C: stw     r0, 1532(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 13;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80369a90(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80369A90: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 80369A94: lwz     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 80369A98: rlwimi r0, r3, 0, 28, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 0u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x0000000Fu) | (rot & 0x0000000Fu);
    }

    // 80369A9C: stw     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 80369AA0: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 80369AA4: oris    r0, r0, 0x0200
    ctx->gpr[0] = ctx->gpr[0] | (0x0200u << 16);

    // 80369AA8: ori     r0, r0, 0x0004
    ctx->gpr[0] = ctx->gpr[0] | 0x0004u;

    // 80369AAC: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805a7f30(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 805A7F30: lis     r10, -13311
    ctx->gpr[10] = ((u32)(s32)(-13311) << 16);

    // 805A7F34: li      r11, 97
    ctx->gpr[11] = (u32)(s32)(97);

    // 805A7F38: stb     r11, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[11]);
    }

    // 805A7F3C: rlwinm r12, r3, 1, 0, 30
    {
        ctx->gpr[12] = dolrecomp_rotl32(ctx->gpr[3], 1u) & 0xFFFFFFFEu;
    }

    // 805A7F40: lis     r3, -508
    ctx->gpr[3] = ((u32)(s32)(-508) << 16);

    // 805A7F44: addi    r4, r4, -1
    ctx->gpr[4] = ctx->gpr[4] + (u32)(s32)(-1);

    // 805A7F48: addi    r0, r3, -1
    ctx->gpr[0] = ctx->gpr[3] + (u32)(s32)(-1);

    // 805A7F4C: stw     r0, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 805A7F50: rlwinm r3, r5, 16, 8, 15
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[5], 16u) & 0x00FF0000u;
    }

    // 805A7F54: rlwinm r5, r6, 17, 7, 14
    {
        ctx->gpr[5] = dolrecomp_rotl32(ctx->gpr[6], 17u) & 0x01FE0000u;
    }

    // 805A7F58: or   r4, r4, r3
    {
        ctx->gpr[4] = ctx->gpr[4] | ctx->gpr[3];
    }

    // 805A7F5C: addi    r0, r12, 48
    ctx->gpr[0] = ctx->gpr[12] + (u32)(s32)(48);

    // 805A7F60: rlwinm r3, r0, 24, 0, 7
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[0], 24u) & 0xFF000000u;
    }

    // 805A7F64: stb     r11, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[11]);
    }

    // 805A7F68: or   r4, r5, r4
    {
        ctx->gpr[4] = ctx->gpr[5] | ctx->gpr[4];
    }

    // 805A7F6C: addi    r0, r12, 49
    ctx->gpr[0] = ctx->gpr[12] + (u32)(s32)(49);

    // 805A7F70: or   r3, r4, r3
    {
        ctx->gpr[3] = ctx->gpr[4] | ctx->gpr[3];
    }

    // 805A7F74: stw     r3, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 805A7F78: addi    r4, r7, -1
    ctx->gpr[4] = ctx->gpr[7] + (u32)(s32)(-1);

    // 805A7F7C: rlwinm r5, r9, 17, 7, 14
    {
        ctx->gpr[5] = dolrecomp_rotl32(ctx->gpr[9], 17u) & 0x01FE0000u;
    }

    // 805A7F80: rlwinm r3, r8, 16, 8, 15
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[8], 16u) & 0x00FF0000u;
    }

    // 805A7F84: stb     r11, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[11]);
    }

    // 805A7F88: or   r3, r4, r3
    {
        ctx->gpr[3] = ctx->gpr[4] | ctx->gpr[3];
    }

    // 805A7F8C: rlwinm r0, r0, 24, 0, 7
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[0], 24u) & 0xFF000000u;
    }

    // 805A7F90: or   r3, r5, r3
    {
        ctx->gpr[3] = ctx->gpr[5] | ctx->gpr[3];
    }

    // 805A7F94: or   r0, r3, r0
    {
        ctx->gpr[0] = ctx->gpr[3] | ctx->gpr[0];
    }

    // 805A7F98: stw     r0, -32768(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 28;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036dfd0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036DFD0: lwz     r10, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[10] = mem_read32(ctx, ea);
    }

    // 8036DFD4: addi    r0, r3, -3
    ctx->gpr[0] = ctx->gpr[3] + (u32)(s32)(-3);

    // 8036DFD8: addi    r8, r3, -2
    ctx->gpr[8] = ctx->gpr[3] + (u32)(s32)(-2);

    // 8036DFDC: lis     r7, -13311
    ctx->gpr[7] = ((u32)(s32)(-13311) << 16);

    // 8036DFE0: lwz     r9, 544(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(544);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036DFE4: cntlzw r0, r0
    {
        u32 v = ctx->gpr[0];
        u32 n = 0;
        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;
        ctx->gpr[0] = n;
    }

    // 8036DFE8: rlwimi r9, r0, 6, 20, 20
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 6u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000800u) | (rot & 0x00000800u);
    }

    // 8036DFEC: cntlzw r8, r8
    {
        u32 v = ctx->gpr[8];
        u32 n = 0;
        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;
        ctx->gpr[8] = n;
    }

    // 8036DFF0: li      r0, 97
    ctx->gpr[0] = (u32)(s32)(97);

    // 8036DFF4: stb     r0, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036DFF8: rlwimi r9, r3, 0, 31, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 0u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000001u) | (rot & 0x00000001u);
    }

    // 8036DFFC: rlwimi r9, r8, 28, 30, 30
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[8], 28u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000002u) | (rot & 0x00000002u);
    }

    // 8036E000: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036E004: rlwimi r9, r6, 12, 16, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[6], 12u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x0000F000u) | (rot & 0x0000F000u);
    }

    // 8036E008: rlwimi r9, r4, 8, 21, 23
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 8u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000700u) | (rot & 0x00000700u);
    }

    // 8036E00C: rlwimi r9, r5, 5, 24, 26
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 5u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x000000E0u) | (rot & 0x000000E0u);
    }

    // 8036E010: stw     r9, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036E014: stw     r9, 544(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(544);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036E018: sth     r0, 2(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 20;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036e0c0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036E0C0: lwz     r7, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 8036E0C4: lis     r4, -13311
    ctx->gpr[4] = ((u32)(s32)(-13311) << 16);

    // 8036E0C8: li      r5, 97
    ctx->gpr[5] = (u32)(s32)(97);

    // 8036E0CC: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036E0D0: lwz     r6, 556(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(556);
        ctx->gpr[6] = mem_read32(ctx, ea);
    }

    // 8036E0D4: rlwimi r6, r3, 6, 25, 25
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 6u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x00000040u) | (rot & 0x00000040u);
    }

    // 8036E0D8: stw     r6, 556(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(556);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036E0DC: stb     r5, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[5]);
    }

    // 8036E0E0: lwz     r3, 556(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(556);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036E0E4: stw     r3, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036E0E8: sth     r0, 2(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036f260(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036F260: lis     r6, -13311
    ctx->gpr[6] = ((u32)(s32)(-13311) << 16);

    // 8036F264: li      r0, 16
    ctx->gpr[0] = (u32)(s32)(16);

    // 8036F268: stb     r0, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036F26C: li      r5, 4101
    ctx->gpr[5] = (u32)(s32)(4101);

    // 8036F270: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036F274: li      r0, 1
    ctx->gpr[0] = (u32)(s32)(1);

    // 8036F278: stw     r5, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[5]);
    }

    // 8036F27C: stw     r3, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036F280: sth     r0, 2(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036e080(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036E080: lwz     r9, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036E084: lis     r6, -13311
    ctx->gpr[6] = ((u32)(s32)(-13311) << 16);

    // 8036E088: li      r7, 97
    ctx->gpr[7] = (u32)(s32)(97);

    // 8036E08C: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036E090: lwz     r8, 552(r9)
    {
        u32 ea = ctx->gpr[9] + (u32)(s32)(552);
        ctx->gpr[8] = mem_read32(ctx, ea);
    }

    // 8036E094: rlwimi r8, r3, 0, 31, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 0u);
        ctx->gpr[8] = (ctx->gpr[8] & ~0x00000001u) | (rot & 0x00000001u);
    }

    // 8036E098: rlwimi r8, r4, 1, 28, 30
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 1u);
        ctx->gpr[8] = (ctx->gpr[8] & ~0x0000000Eu) | (rot & 0x0000000Eu);
    }

    // 8036E09C: stb     r7, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[7]);
    }

    // 8036E0A0: rlwimi r8, r5, 4, 27, 27
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 4u);
        ctx->gpr[8] = (ctx->gpr[8] & ~0x00000010u) | (rot & 0x00000010u);
    }

    // 8036E0A4: stw     r8, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[8]);
    }

    // 8036E0A8: stw     r8, 552(r9)
    {
        u32 ea = ctx->gpr[9] + (u32)(s32)(552);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[8]);
    }

    // 8036E0AC: sth     r0, 2(r9)
    {
        u32 ea = ctx->gpr[9] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036bce0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036BCE0: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036BCE4: lwz     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036BCE8: rlwimi r0, r3, 4, 25, 27
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 4u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x00000070u) | (rot & 0x00000070u);
    }

    // 8036BCEC: stw     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036BCF0: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036BCF4: oris    r0, r0, 0x0100
    ctx->gpr[0] = ctx->gpr[0] | (0x0100u << 16);

    // 8036BCF8: ori     r0, r0, 0x0004
    ctx->gpr[0] = ctx->gpr[0] | 0x0004u;

    // 8036BCFC: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036a8b0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036A8B0: lwz     r9, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036A8B4: rlwinm r0, r3, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[3], 2u) & 0xFFFFFFFCu;
    }

    // 8036A8B8: lis     r6, -13311
    ctx->gpr[6] = ((u32)(s32)(-13311) << 16);

    // 8036A8BC: li      r3, 97
    ctx->gpr[3] = (u32)(s32)(97);

    // 8036A8C0: add   r8, r9, r0
    {
        u32 a = ctx->gpr[9];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[8] = res;
    }

    // 8036A8C4: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036A8C8: lwz     r7, 264(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(264);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 8036A8CC: rlwimi r7, r4, 18, 13, 13
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 18u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x00040000u) | (rot & 0x00040000u);
    }

    // 8036A8D0: rlwimi r7, r5, 19, 12, 12
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 19u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x00080000u) | (rot & 0x00080000u);
    }

    // 8036A8D4: stw     r7, 264(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(264);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[7]);
    }

    // 8036A8D8: stb     r3, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[3]);
    }

    // 8036A8DC: lwz     r3, 264(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(264);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036A8E0: stw     r3, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036A8E4: sth     r0, 2(r9)
    {
        u32 ea = ctx->gpr[9] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d540(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D540: lwz     r11, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[11] = mem_read32(ctx, ea);
    }

    // 8036D544: rlwinm r0, r3, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[3], 2u) & 0xFFFFFFFCu;
    }

    // 8036D548: lis     r3, -13311
    ctx->gpr[3] = ((u32)(s32)(-13311) << 16);

    // 8036D54C: li      r8, 97
    ctx->gpr[8] = (u32)(s32)(97);

    // 8036D550: add   r10, r11, r0
    {
        u32 a = ctx->gpr[11];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[10] = res;
    }

    // 8036D554: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D558: lwz     r9, 448(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(448);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036D55C: rlwimi r9, r4, 13, 16, 18
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 13u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x0000E000u) | (rot & 0x0000E000u);
    }

    // 8036D560: rlwimi r9, r5, 10, 19, 21
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 10u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00001C00u) | (rot & 0x00001C00u);
    }

    // 8036D564: stb     r8, -32768(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[8]);
    }

    // 8036D568: rlwimi r9, r6, 7, 22, 24
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[6], 7u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000380u) | (rot & 0x00000380u);
    }

    // 8036D56C: rlwimi r9, r7, 4, 25, 27
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[7], 4u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000070u) | (rot & 0x00000070u);
    }

    // 8036D570: stw     r9, -32768(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036D574: stw     r9, 448(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(448);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036D578: sth     r0, 2(r11)
    {
        u32 ea = ctx->gpr[11] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d380(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D380: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036D384: lwz     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036D388: rlwimi r0, r3, 16, 13, 15
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 16u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x00070000u) | (rot & 0x00070000u);
    }

    // 8036D38C: stw     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036D390: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036D394: ori     r0, r0, 0x0006
    ctx->gpr[0] = ctx->gpr[0] | 0x0006u;

    // 8036D398: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d500(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D500: lwz     r11, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[11] = mem_read32(ctx, ea);
    }

    // 8036D504: rlwinm r0, r3, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[3], 2u) & 0xFFFFFFFCu;
    }

    // 8036D508: lis     r3, -13311
    ctx->gpr[3] = ((u32)(s32)(-13311) << 16);

    // 8036D50C: li      r8, 97
    ctx->gpr[8] = (u32)(s32)(97);

    // 8036D510: add   r10, r11, r0
    {
        u32 a = ctx->gpr[11];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[10] = res;
    }

    // 8036D514: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D518: lwz     r9, 384(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(384);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036D51C: rlwimi r9, r4, 12, 16, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 12u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x0000F000u) | (rot & 0x0000F000u);
    }

    // 8036D520: rlwimi r9, r5, 8, 20, 23
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 8u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00000F00u) | (rot & 0x00000F00u);
    }

    // 8036D524: stb     r8, -32768(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[8]);
    }

    // 8036D528: rlwimi r9, r6, 4, 24, 27
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[6], 4u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x000000F0u) | (rot & 0x000000F0u);
    }

    // 8036D52C: rlwimi r9, r7, 0, 28, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[7], 0u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x0000000Fu) | (rot & 0x0000000Fu);
    }

    // 8036D530: stw     r9, -32768(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036D534: stw     r9, 384(r10)
    {
        u32 ea = ctx->gpr[10] + (u32)(s32)(384);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036D538: sth     r0, 2(r11)
    {
        u32 ea = ctx->gpr[11] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036a920(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036A920: lwz     r7, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 8036A924: lis     r5, -13311
    ctx->gpr[5] = ((u32)(s32)(-13311) << 16);

    // 8036A928: li      r6, 97
    ctx->gpr[6] = (u32)(s32)(97);

    // 8036A92C: lis     r4, -504
    ctx->gpr[4] = ((u32)(s32)(-504) << 16);

    // 8036A930: lwz     r0, 596(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(596);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036A934: rlwimi r0, r3, 19, 12, 12
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 19u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x00080000u) | (rot & 0x00080000u);
    }

    // 8036A938: stw     r0, 596(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036A93C: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036A940: stb     r6, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[6]);
    }

    // 8036A944: stw     r4, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 8036A948: stb     r6, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[6]);
    }

    // 8036A94C: lwz     r3, 596(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(596);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036A950: stw     r3, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036A954: sth     r0, 2(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036a8f0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036A8F0: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036A8F4: rlwinm r5, r3, 31, 31, 31
    {
        ctx->gpr[5] = dolrecomp_rotl32(ctx->gpr[3], 31u) & 0x00000001u;
    }

    // 8036A8F8: rlwimi r5, r3, 1, 30, 30
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 1u);
        ctx->gpr[5] = (ctx->gpr[5] & ~0x00000002u) | (rot & 0x00000002u);
    }

    // 8036A8FC: lwz     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036A900: rlwimi r0, r5, 14, 16, 17
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 14u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x0000C000u) | (rot & 0x0000C000u);
    }

    // 8036A904: stw     r0, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036A908: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036A90C: ori     r0, r0, 0x0004
    ctx->gpr[0] = ctx->gpr[0] | 0x0004u;

    // 8036A910: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036ef30(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036EF30: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036EF34: lwz     r0, 128(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(128);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036EF38: rlwimi r0, r3, 0, 26, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 0u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x0000003Fu) | (rot & 0x0000003Fu);
    }

    // 8036EF3C: stw     r0, 128(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(128);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036EF40: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036EF44: oris    r0, r0, 0x0400
    ctx->gpr[0] = ctx->gpr[0] | (0x0400u << 16);

    // 8036EF48: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036db00(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036DB00: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036DB04: addi    r0, r3, -1
    ctx->gpr[0] = ctx->gpr[3] + (u32)(s32)(-1);

    // 8036DB08: lwz     r3, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036DB0C: rlwimi r3, r0, 10, 18, 21
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 10u);
        ctx->gpr[3] = (ctx->gpr[3] & ~0x00003C00u) | (rot & 0x00003C00u);
    }

    // 8036DB10: stw     r3, 596(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(596);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036DB14: lwz     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036DB18: ori     r0, r0, 0x0004
    ctx->gpr[0] = ctx->gpr[0] | 0x0004u;

    // 8036DB1C: stw     r0, 1532(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d810(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D810: lwz     r9, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 8036D814: rlwinm r0, r3, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[3], 2u) & 0xFFFFFFFCu;
    }

    // 8036D818: lis     r6, -13311
    ctx->gpr[6] = ((u32)(s32)(-13311) << 16);

    // 8036D81C: li      r3, 97
    ctx->gpr[3] = (u32)(s32)(97);

    // 8036D820: add   r8, r9, r0
    {
        u32 a = ctx->gpr[9];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[8] = res;
    }

    // 8036D824: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D828: lwz     r7, 448(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(448);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 8036D82C: rlwimi r7, r4, 0, 30, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 0u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x00000003u) | (rot & 0x00000003u);
    }

    // 8036D830: rlwimi r7, r5, 2, 28, 29
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 2u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x0000000Cu) | (rot & 0x0000000Cu);
    }

    // 8036D834: stw     r7, 448(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(448);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[7]);
    }

    // 8036D838: stb     r3, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[3]);
    }

    // 8036D83C: lwz     r3, 448(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(448);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036D840: stw     r3, -32768(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036D844: sth     r0, 2(r9)
    {
        u32 ea = ctx->gpr[9] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 15;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036ee10(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 8036EE10: lis     r5, -13311
    ctx->gpr[5] = ((u32)(s32)(-13311) << 16);

    // 8036EE14: li      r0, 16
    ctx->gpr[0] = (u32)(s32)(16);

    // 8036EE18: stb     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036EE1C: rlwinm r0, r4, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 2u) & 0xFFFFFFFCu;
    }

    // 8036EE20: oris    r0, r0, 0x000B
    ctx->gpr[0] = ctx->gpr[0] | (0x000Bu << 16);

    // 8036EE24: addi    r4, r5, -32768
    ctx->gpr[4] = ctx->gpr[5] + (u32)(s32)(-32768);

    // 8036EE28: stw     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036EE2C: psq_l   f5, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 5u, ea, false, 0u, false, 0x8036EE2Cu);
        if (ctx->exception) return true;
    }

    // 8036EE30: psq_l   f4, 8(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x8036EE30u);
        if (ctx->exception) return true;
    }

    // 8036EE34: psq_l   f3, 16(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ppc_psq_load_inline(ctx, 3u, ea, false, 0u, false, 0x8036EE34u);
        if (ctx->exception) return true;
    }

    // 8036EE38: psq_l   f2, 24(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x8036EE38u);
        if (ctx->exception) return true;
    }

    // 8036EE3C: psq_l   f1, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_load_inline(ctx, 1u, ea, false, 0u, false, 0x8036EE3Cu);
        if (ctx->exception) return true;
    }

    // 8036EE40: psq_l   f0, 40(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x8036EE40u);
        if (ctx->exception) return true;
    }

    // 8036EE44: psq_st   f5, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 5u, ea, false, 0u, false, 0x8036EE44u);
        if (ctx->exception) return true;
    }

    // 8036EE48: psq_st   f4, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 4u, ea, false, 0u, false, 0x8036EE48u);
        if (ctx->exception) return true;
    }

    // 8036EE4C: psq_st   f3, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 3u, ea, false, 0u, false, 0x8036EE4Cu);
        if (ctx->exception) return true;
    }

    // 8036EE50: psq_st   f2, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x8036EE50u);
        if (ctx->exception) return true;
    }

    // 8036EE54: psq_st   f1, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 1u, ea, false, 0u, false, 0x8036EE54u);
        if (ctx->exception) return true;
    }

    // 8036EE58: psq_st   f0, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 0u, ea, false, 0u, false, 0x8036EE58u);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 20;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d8d0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D8D0: lis     r8, -13311
    ctx->gpr[8] = ((u32)(s32)(-13311) << 16);

    // 8036D8D4: li      r0, 97
    ctx->gpr[0] = (u32)(s32)(97);

    // 8036D8D8: stb     r0, -32768(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036D8DC: lis     r9, -3328
    ctx->gpr[9] = ((u32)(s32)(-3328) << 16);

    // 8036D8E0: rlwimi r9, r4, 0, 24, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 0u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x000000FFu) | (rot & 0x000000FFu);
    }

    // 8036D8E4: lwz     r4, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 8036D8E8: rlwimi r9, r7, 8, 16, 23
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[7], 8u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x0000FF00u) | (rot & 0x0000FF00u);
    }

    // 8036D8EC: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D8F0: rlwimi r9, r3, 16, 13, 15
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 16u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00070000u) | (rot & 0x00070000u);
    }

    // 8036D8F4: rlwimi r9, r6, 19, 10, 12
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[6], 19u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00380000u) | (rot & 0x00380000u);
    }

    // 8036D8F8: rlwimi r9, r5, 22, 8, 9
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 22u);
        ctx->gpr[9] = (ctx->gpr[9] & ~0x00C00000u) | (rot & 0x00C00000u);
    }

    // 8036D8FC: stw     r9, -32768(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[9]);
    }

    // 8036D900: sth     r0, 2(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80191f1c(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 80191F1C: lfs     f1, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

    // 80191F20: lfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 80191F24: stfs     f0, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 80191F28: stfs     f1, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036b920(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8036B920: fneg    f4, f1
    ctx->fpr[4] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[1]) ^ 0x8000000000000000ull);

    // 8036B924: fneg    f1, f2
    ctx->fpr[1] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[2]) ^ 0x8000000000000000ull);

    // 8036B928: fneg    f0, f3
    ctx->fpr[0] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[3]) ^ 0x8000000000000000ull);

    // 8036B92C: stfs     f4, 52(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(52);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

    // 8036B930: stfs     f1, 56(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(56);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 8036B934: stfs     f0, 60(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(60);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80348b30(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 80348B30: psq_l   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x80348B30u);
        if (ctx->exception) return true;
    }

    // 80348B34: psq_l   f4, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x80348B34u);
        if (ctx->exception) return true;
    }

    // 80348B38: ps_add  f6, f2, f4
    ppc_ps_add_op(ctx, 6, 2, 4);

    // 80348B3C: psq_st   f6, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 6u, ea, false, 0u, false, 0x80348B3Cu);
        if (ctx->exception) return true;
    }

    // 80348B40: psq_l   f3, 8(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 3u, ea, true, 0u, false, 0x80348B40u);
        if (ctx->exception) return true;
    }

    // 80348B44: psq_l   f5, 8(r4), 1, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 5u, ea, true, 0u, false, 0x80348B44u);
        if (ctx->exception) return true;
    }

    // 80348B48: ps_add  f7, f3, f5
    ppc_ps_add_op(ctx, 7, 3, 5);

    // 80348B4C: psq_st   f7, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 7u, ea, true, 0u, false, 0x80348B4Cu);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036b940(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8036B940: lfs     f0, 52(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(52);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8036B944: lfs     f1, 56(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(56);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

    // 8036B948: fneg    f2, f0
    ctx->fpr[2] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[0]) ^ 0x8000000000000000ull);

    // 8036B94C: lfs     f0, 60(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(60);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8036B950: fneg    f1, f1
    ctx->fpr[1] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[1]) ^ 0x8000000000000000ull);

    // 8036B954: stfs     f2, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 8036B958: fneg    f0, f0
    ctx->fpr[0] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[0]) ^ 0x8000000000000000ull);

    // 8036B95C: stfs     f1, 0(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 8036B960: stfs     f0, 0(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_800197b4(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 800197B4: psq_l   f0, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x800197B4u);
        if (ctx->exception) return true;
    }

    // 800197B8: psq_l   f1, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 1u, ea, false, 0u, false, 0x800197B8u);
        if (ctx->exception) return true;
    }

    // 800197BC: ps_add  f2, f0, f1
    ppc_ps_add_op(ctx, 2, 0, 1);

    // 800197C0: psq_l   f0, 8(r4), 1, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 0u, ea, true, 0u, false, 0x800197C0u);
        if (ctx->exception) return true;
    }

    // 800197C4: psq_l   f1, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 1u, ea, true, 0u, false, 0x800197C4u);
        if (ctx->exception) return true;
    }

    // 800197C8: psq_st   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x800197C8u);
        if (ctx->exception) return true;
    }

    // 800197CC: ps_add  f2, f0, f1
    ppc_ps_add_op(ctx, 2, 0, 1);

    // 800197D0: psq_st   f2, 8(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 2u, ea, true, 0u, false, 0x800197D0u);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805c0240(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 805C0240: psq_l   f0, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x805C0240u);
        if (ctx->exception) return true;
    }

    // 805C0244: psq_l   f2, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x805C0244u);
        if (ctx->exception) return true;
    }

    // 805C0248: psq_l   f4, 16(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(16);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x805C0248u);
        if (ctx->exception) return true;
    }

    // 805C024C: psq_l   f5, 32(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(32);
        ppc_psq_load_inline(ctx, 5u, ea, false, 0u, false, 0x805C024Cu);
        if (ctx->exception) return true;
    }

    // 805C0250: ps_mul  f2, f2, f0
    ppc_ps_mul_op(ctx, 2, 2, 0);

    // 805C0254: ps_mul  f4, f4, f0
    ppc_ps_mul_op(ctx, 4, 4, 0);

    // 805C0258: psq_l   f1, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 1u, ea, true, 0u, false, 0x805C0258u);
        if (ctx->exception) return true;
    }

    // 805C025C: ps_mul  f5, f5, f0
    ppc_ps_mul_op(ctx, 5, 5, 0);

    // 805C0260: psq_l   f3, 8(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 3u, ea, false, 0u, false, 0x805C0260u);
        if (ctx->exception) return true;
    }

    // 805C0264: psq_l   f0, 24(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(24);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x805C0264u);
        if (ctx->exception) return true;
    }

    // 805C0268: psq_l   f6, 40(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(40);
        ppc_psq_load_inline(ctx, 6u, ea, false, 0u, false, 0x805C0268u);
        if (ctx->exception) return true;
    }

    // 805C026C: ps_mul  f3, f3, f1
    ppc_ps_mul_op(ctx, 3, 3, 1);

    // 805C0270: psq_st   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x805C0270u);
        if (ctx->exception) return true;
    }

    // 805C0274: ps_mul  f0, f0, f1
    ppc_ps_mul_op(ctx, 0, 0, 1);

    // 805C0278: ps_mul  f6, f6, f1
    ppc_ps_mul_op(ctx, 6, 6, 1);

    // 805C027C: psq_st   f3, 8(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 3u, ea, false, 0u, false, 0x805C027Cu);
        if (ctx->exception) return true;
    }

    // 805C0280: psq_st   f4, 16(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ppc_psq_store_inline(ctx, 4u, ea, false, 0u, false, 0x805C0280u);
        if (ctx->exception) return true;
    }

    // 805C0284: psq_st   f0, 24(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ppc_psq_store_inline(ctx, 0u, ea, false, 0u, false, 0x805C0284u);
        if (ctx->exception) return true;
    }

    // 805C0288: psq_st   f5, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_store_inline(ctx, 5u, ea, false, 0u, false, 0x805C0288u);
        if (ctx->exception) return true;
    }

    // 805C028C: psq_st   f6, 40(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        ppc_psq_store_inline(ctx, 6u, ea, false, 0u, false, 0x805C028Cu);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 21;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_803488a0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 803488A0: psq_l   f0, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x803488A0u);
        if (ctx->exception) return true;
    }

    // 803488A4: psq_l   f6, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 6u, ea, false, 0u, false, 0x803488A4u);
        if (ctx->exception) return true;
    }

    // 803488A8: psq_l   f2, 16(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x803488A8u);
        if (ctx->exception) return true;
    }

    // 803488AC: ps_mul  f8, f0, f6
    ppc_ps_mul_op(ctx, 8, 0, 6);

    // 803488B0: psq_l   f4, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x803488B0u);
        if (ctx->exception) return true;
    }

    // 803488B4: ps_mul  f10, f2, f6
    ppc_ps_mul_op(ctx, 10, 2, 6);

    // 803488B8: psq_l   f7, 8(r4), 1, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 7u, ea, true, 0u, false, 0x803488B8u);
        if (ctx->exception) return true;
    }

    // 803488BC: ps_mul  f12, f4, f6
    ppc_ps_mul_op(ctx, 12, 4, 6);

    // 803488C0: psq_l   f3, 24(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ppc_psq_load_inline(ctx, 3u, ea, false, 0u, false, 0x803488C0u);
        if (ctx->exception) return true;
    }

    // 803488C4: ps_sum0  f8, f8, f8, f8
    ppc_ps_sum0(ctx, 8, 8, 8, 8);

    // 803488C8: psq_l   f5, 40(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        ppc_psq_load_inline(ctx, 5u, ea, false, 0u, false, 0x803488C8u);
        if (ctx->exception) return true;
    }

    // 803488CC: ps_sum0  f10, f10, f10, f10
    ppc_ps_sum0(ctx, 10, 10, 10, 10);

    // 803488D0: psq_l   f1, 8(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 1u, ea, false, 0u, false, 0x803488D0u);
        if (ctx->exception) return true;
    }

    // 803488D4: ps_sum0  f12, f12, f12, f12
    ppc_ps_sum0(ctx, 12, 12, 12, 12);

    // 803488D8: ps_madd  f9, f1, f7, f8
    ppc_ps_madd_op(ctx, 9, 1, 7, 8, false, false);

    // 803488DC: psq_st   f9, 0(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 9u, ea, true, 0u, false, 0x803488DCu);
        if (ctx->exception) return true;
    }

    // 803488E0: ps_madd  f11, f3, f7, f10
    ppc_ps_madd_op(ctx, 11, 3, 7, 10, false, false);

    // 803488E4: psq_st   f11, 4(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4);
        ppc_psq_store_inline(ctx, 11u, ea, true, 0u, false, 0x803488E4u);
        if (ctx->exception) return true;
    }

    // 803488E8: ps_madd  f13, f5, f7, f12
    ppc_ps_madd_op(ctx, 13, 5, 7, 12, false, false);

    // 803488EC: psq_st   f13, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 13u, ea, true, 0u, false, 0x803488ECu);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805a82a0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 805A82A0: lis     r5, -13311
    ctx->gpr[5] = ((u32)(s32)(-13311) << 16);

    // 805A82A4: li      r0, 16
    ctx->gpr[0] = (u32)(s32)(16);

    // 805A82A8: stb     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 805A82AC: li      r4, 1
    ctx->gpr[4] = (u32)(s32)(1);

    // 805A82B0: lwz     r7, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 805A82B4: li      r0, 4120
    ctx->gpr[0] = (u32)(s32)(4120);

    // 805A82B8: lwz     r8, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ctx->gpr[8] = mem_read32(ctx, ea);
    }

    // 805A82BC: sth     r4, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[4]);
    }

    // 805A82C0: rlwinm r7, r7, 6, 0, 25
    {
        ctx->gpr[7] = dolrecomp_rotl32(ctx->gpr[7], 6u) & 0xFFFFFFC0u;
    }

    // 805A82C4: lwz     r6, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[6] = mem_read32(ctx, ea);
    }

    // 805A82C8: rlwinm r8, r8, 18, 0, 13
    {
        ctx->gpr[8] = dolrecomp_rotl32(ctx->gpr[8], 18u) & 0xFFFC0000u;
    }

    // 805A82CC: lwz     r9, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        ctx->gpr[9] = mem_read32(ctx, ea);
    }

    // 805A82D0: rlwinm r4, r6, 12, 0, 19
    {
        ctx->gpr[4] = dolrecomp_rotl32(ctx->gpr[6], 12u) & 0xFFFFF000u;
    }

    // 805A82D4: lwz     r6, 24(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ctx->gpr[6] = mem_read32(ctx, ea);
    }

    // 805A82D8: or   r7, r7, r4
    {
        ctx->gpr[7] = ctx->gpr[7] | ctx->gpr[4];
    }

    // 805A82DC: lwz     r4, 20(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(20);
        ctx->gpr[4] = mem_read32(ctx, ea);
    }

    // 805A82E0: or   r8, r8, r7
    {
        ctx->gpr[8] = ctx->gpr[8] | ctx->gpr[7];
    }

    // 805A82E4: lwz     r7, 28(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(28);
        ctx->gpr[7] = mem_read32(ctx, ea);
    }

    // 805A82E8: sth     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

    // 805A82EC: rlwinm r9, r9, 24, 0, 7
    {
        ctx->gpr[9] = dolrecomp_rotl32(ctx->gpr[9], 24u) & 0xFF000000u;
    }

    // 805A82F0: rlwinm r0, r4, 6, 0, 25
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 6u) & 0xFFFFFFC0u;
    }

    // 805A82F4: lwz     r3, 16(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 805A82F8: or   r8, r9, r8
    {
        ctx->gpr[8] = ctx->gpr[9] | ctx->gpr[8];
    }

    // 805A82FC: stw     r8, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[8]);
    }

    // 805A8300: or   r0, r3, r0
    {
        ctx->gpr[0] = ctx->gpr[3] | ctx->gpr[0];
    }

    // 805A8304: rlwinm r4, r6, 12, 0, 19
    {
        ctx->gpr[4] = dolrecomp_rotl32(ctx->gpr[6], 12u) & 0xFFFFF000u;
    }

    // 805A8308: rlwinm r3, r7, 18, 0, 13
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[7], 18u) & 0xFFFC0000u;
    }

    // 805A830C: or   r0, r4, r0
    {
        ctx->gpr[0] = ctx->gpr[4] | ctx->gpr[0];
    }

    // 805A8310: or   r0, r3, r0
    {
        ctx->gpr[0] = ctx->gpr[3] | ctx->gpr[0];
    }

    // 805A8314: stw     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805c02a0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 805C02A0: psq_l   f2, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x805C02A0u);
        if (ctx->exception) return true;
    }

    // 805C02A4: psq_l   f0, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x805C02A4u);
        if (ctx->exception) return true;
    }

    // 805C02A8: psq_l   f3, 8(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 3u, ea, false, 0u, false, 0x805C02A8u);
        if (ctx->exception) return true;
    }

    // 805C02AC: psq_l   f4, 16(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(16);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x805C02ACu);
        if (ctx->exception) return true;
    }

    // 805C02B0: ps_mul  f8, f2, f0
    ppc_ps_mul_op(ctx, 8, 2, 0);

    // 805C02B4: psq_l   f1, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 1u, ea, true, 0u, false, 0x805C02B4u);
        if (ctx->exception) return true;
    }

    // 805C02B8: psq_l   f5, 24(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(24);
        ppc_psq_load_inline(ctx, 5u, ea, false, 0u, false, 0x805C02B8u);
        if (ctx->exception) return true;
    }

    // 805C02BC: ps_madd  f9, f3, f1, f8
    ppc_ps_madd_op(ctx, 9, 3, 1, 8, false, false);

    // 805C02C0: psq_l   f6, 32(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(32);
        ppc_psq_load_inline(ctx, 6u, ea, false, 0u, false, 0x805C02C0u);
        if (ctx->exception) return true;
    }

    // 805C02C4: ps_mul  f8, f4, f0
    ppc_ps_mul_op(ctx, 8, 4, 0);

    // 805C02C8: psq_l   f7, 40(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(40);
        ppc_psq_load_inline(ctx, 7u, ea, false, 0u, false, 0x805C02C8u);
        if (ctx->exception) return true;
    }

    // 805C02CC: psq_st   f3, 8(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 3u, ea, false, 0u, false, 0x805C02CCu);
        if (ctx->exception) return true;
    }

    // 805C02D0: ps_sum0  f10, f9, f10, f9
    ppc_ps_sum0(ctx, 10, 9, 10, 9);

    // 805C02D4: ps_madd  f9, f5, f1, f8
    ppc_ps_madd_op(ctx, 9, 5, 1, 8, false, false);

    // 805C02D8: psq_st   f5, 24(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ppc_psq_store_inline(ctx, 5u, ea, false, 0u, false, 0x805C02D8u);
        if (ctx->exception) return true;
    }

    // 805C02DC: ps_mul  f8, f6, f0
    ppc_ps_mul_op(ctx, 8, 6, 0);

    // 805C02E0: psq_st   f10, 12(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        ppc_psq_store_inline(ctx, 10u, ea, true, 0u, false, 0x805C02E0u);
        if (ctx->exception) return true;
    }

    // 805C02E4: ps_sum0  f10, f9, f10, f9
    ppc_ps_sum0(ctx, 10, 9, 10, 9);

    // 805C02E8: ps_madd  f9, f7, f1, f8
    ppc_ps_madd_op(ctx, 9, 7, 1, 8, false, false);

    // 805C02EC: psq_st   f7, 40(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        ppc_psq_store_inline(ctx, 7u, ea, false, 0u, false, 0x805C02ECu);
        if (ctx->exception) return true;
    }

    // 805C02F0: psq_st   f10, 28(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(28);
        ppc_psq_store_inline(ctx, 10u, ea, true, 0u, false, 0x805C02F0u);
        if (ctx->exception) return true;
    }

    // 805C02F4: ps_sum0  f10, f9, f10, f9
    ppc_ps_sum0(ctx, 10, 9, 10, 9);

    // 805C02F8: psq_st   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x805C02F8u);
        if (ctx->exception) return true;
    }

    // 805C02FC: psq_st   f4, 16(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ppc_psq_store_inline(ctx, 4u, ea, false, 0u, false, 0x805C02FCu);
        if (ctx->exception) return true;
    }

    // 805C0300: psq_st   f6, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_store_inline(ctx, 6u, ea, false, 0u, false, 0x805C0300u);
        if (ctx->exception) return true;
    }

    // 805C0304: psq_st   f10, 44(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(44);
        ppc_psq_store_inline(ctx, 10u, ea, true, 0u, false, 0x805C0304u);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805e3a6c(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 805E3A6C: lis     r5, -32635
    ctx->gpr[5] = ((u32)(s32)(-32635) << 16);

    // 805E3A70: lfs     f0, 4704(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4704);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3A74: addi    r5, r5, 4704
    ctx->gpr[5] = ctx->gpr[5] + (u32)(s32)(4704);

    // 805E3A78: stfs     f0, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 805E3A7C: lfs     f0, 4(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3A80: stfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 7;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805e3a88(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 805E3A88: lis     r5, -32635
    ctx->gpr[5] = ((u32)(s32)(-32635) << 16);

    // 805E3A8C: lfs     f0, 4732(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4732);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3A90: addi    r5, r5, 4732
    ctx->gpr[5] = ctx->gpr[5] + (u32)(s32)(4732);

    // 805E3A94: stfs     f0, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 805E3A98: lfs     f0, 4(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3A9C: stfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 7;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036b900(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8036B900: lfs     f0, 40(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8036B904: stfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 8036B908: lfs     f0, 44(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(44);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8036B90C: stfs     f0, 0(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 8036B910: lfs     f0, 48(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(48);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8036B914: stfs     f0, 0(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 7;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036ba80(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036BA80: lwz     r0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036BA84: stw     r0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036baa0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 8036BAA0: cntlzw r0, r4
    {
        u32 v = ctx->gpr[4];
        u32 n = 0;
        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;
        ctx->gpr[0] = n;
    }

    // 8036BAA4: lis     r4, -13311
    ctx->gpr[4] = ((u32)(s32)(-13311) << 16);

    // 8036BAA8: subfic  r5, r0, 31
    {
        u64 res = (u64)(u32)(s32)(31) + (u64)(~ctx->gpr[0]) + 1u;
        ctx->gpr[5] = (u32)res;
        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(res >> 32) & 1u) << 29);
    }

    // 8036BAAC: rlwinm r5, r5, 4, 25, 27
    {
        ctx->gpr[5] = dolrecomp_rotl32(ctx->gpr[5], 4u) & 0x00000070u;
    }

    // 8036BAB0: li      r0, 16
    ctx->gpr[0] = (u32)(s32)(16);

    // 8036BAB4: stb     r0, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036BAB8: addi    r0, r5, 1536
    ctx->gpr[0] = ctx->gpr[5] + (u32)(s32)(1536);

    // 8036BABC: oris    r0, r0, 0x000F
    ctx->gpr[0] = ctx->gpr[0] | (0x000Fu << 16);

    // 8036BAC0: addi    r5, r4, -32768
    ctx->gpr[5] = ctx->gpr[4] + (u32)(s32)(-32768);

    // 8036BAC4: stw     r0, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036BAC8: lwz     r0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036BACC: xor   r6, r6, r6
    {
        ctx->gpr[6] = ctx->gpr[6] ^ ctx->gpr[6];
    }

    // 8036BAD0: psq_l   f5, 16(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ppc_psq_load_inline(ctx, 5u, ea, false, 0u, false, 0x8036BAD0u);
        if (ctx->exception) return true;
    }

    // 8036BAD4: psq_l   f4, 24(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x8036BAD4u);
        if (ctx->exception) return true;
    }

    // 8036BAD8: psq_l   f3, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_load_inline(ctx, 3u, ea, false, 0u, false, 0x8036BAD8u);
        if (ctx->exception) return true;
    }

    // 8036BADC: psq_l   f2, 40(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x8036BADCu);
        if (ctx->exception) return true;
    }

    // 8036BAE0: psq_l   f1, 48(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(48);
        ppc_psq_load_inline(ctx, 1u, ea, false, 0u, false, 0x8036BAE0u);
        if (ctx->exception) return true;
    }

    // 8036BAE4: psq_l   f0, 56(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(56);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x8036BAE4u);
        if (ctx->exception) return true;
    }

    // 8036BAE8: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036BAEC: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036BAF0: stw     r6, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8036BAF4: stw     r0, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036BAF8: psq_st   f5, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 5u, ea, false, 0u, false, 0x8036BAF8u);
        if (ctx->exception) return true;
    }

    // 8036BAFC: psq_st   f4, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 4u, ea, false, 0u, false, 0x8036BAFCu);
        if (ctx->exception) return true;
    }

    // 8036BB00: psq_st   f3, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 3u, ea, false, 0u, false, 0x8036BB00u);
        if (ctx->exception) return true;
    }

    // 8036BB04: psq_st   f2, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x8036BB04u);
        if (ctx->exception) return true;
    }

    // 8036BB08: psq_st   f1, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 1u, ea, false, 0u, false, 0x8036BB08u);
        if (ctx->exception) return true;
    }

    // 8036BB0C: psq_st   f0, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 0u, ea, false, 0u, false, 0x8036BB0Cu);
        if (ctx->exception) return true;
    }

    // 8036BB10: li      r0, 1
    ctx->gpr[0] = (u32)(s32)(1);

    // 8036BB14: lwz     r3, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036BB18: sth     r0, 2(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80348b60(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 80348B60: psq_l   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 2u, ea, false, 0u, false, 0x80348B60u);
        if (ctx->exception) return true;
    }

    // 80348B64: psq_l   f4, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 4u, ea, false, 0u, false, 0x80348B64u);
        if (ctx->exception) return true;
    }

    // 80348B68: ps_sub  f6, f2, f4
    ppc_ps_sub_op(ctx, 6, 2, 4);

    // 80348B6C: psq_st   f6, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 6u, ea, false, 0u, false, 0x80348B6Cu);
        if (ctx->exception) return true;
    }

    // 80348B70: psq_l   f3, 8(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 3u, ea, true, 0u, false, 0x80348B70u);
        if (ctx->exception) return true;
    }

    // 80348B74: psq_l   f5, 8(r4), 1, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 5u, ea, true, 0u, false, 0x80348B74u);
        if (ctx->exception) return true;
    }

    // 80348B78: ps_sub  f7, f3, f5
    ppc_ps_sub_op(ctx, 7, 3, 5);

    // 80348B7C: psq_st   f7, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 7u, ea, true, 0u, false, 0x80348B7Cu);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80047784(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 80047784: lfs     f3, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[3] = value;
        ctx->ps1[3] = value;
    }

    // 80047788: lfs     f2, 4(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(4);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[2] = value;
        ctx->ps1[2] = value;
    }

    // 8004778C: lfs     f1, 8(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

    // 80047790: lfs     f0, 12(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(12);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 80047794: stfs     f3, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[3]));
    }

    // 80047798: stfs     f2, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 8004779C: stfs     f1, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 800477A0: stfs     f0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036eef0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036EEF0: rlwinm r0, r4, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 2u) & 0xFFFFFFFCu;
    }

    // 8036EEF4: lis     r5, -13311
    ctx->gpr[5] = ((u32)(s32)(-13311) << 16);

    // 8036EEF8: subf   r4, r4, r0
    {
        u32 a = ~ctx->gpr[4];
        u32 b = ctx->gpr[0];
        u32 res = a + b + 1u;
        ctx->gpr[4] = res;
    }

    // 8036EEFC: li      r6, 0
    ctx->gpr[6] = (u32)(s32)(0);

    // 8036EF00: li      r0, 40
    ctx->gpr[0] = (u32)(s32)(40);

    // 8036EF04: stb     r0, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036EF08: addi    r4, r4, 1024
    ctx->gpr[4] = ctx->gpr[4] + (u32)(s32)(1024);

    // 8036EF0C: li      r0, 8
    ctx->gpr[0] = (u32)(s32)(8);

    // 8036EF10: rlwimi r6, r4, 0, 20, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 0u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x00000FFFu) | (rot & 0x00000FFFu);
    }

    // 8036EF14: rlwimi r6, r0, 12, 16, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 12u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x0000F000u) | (rot & 0x0000F000u);
    }

    // 8036EF18: rlwimi r6, r3, 16, 0, 15
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 16u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0xFFFF0000u) | (rot & 0xFFFF0000u);
    }

    // 8036EF1C: stw     r6, -32768(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805e3b4c(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 805E3B4C: lis     r3, -32635
    ctx->gpr[3] = ((u32)(s32)(-32635) << 16);

    // 805E3B50: addi    r3, r3, 4732
    ctx->gpr[3] = ctx->gpr[3] + (u32)(s32)(4732);

    // 805E3B54: lfs     f1, 24(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80462b0c(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80462B0C: lis     r4, -32646
    ctx->gpr[4] = ((u32)(s32)(-32646) << 16);

    // 80462B10: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 80462B14: addi    r4, r4, 14400
    ctx->gpr[4] = ctx->gpr[4] + (u32)(s32)(14400);

    // 80462B18: stw     r4, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 80462B1C: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 80462B20: stw     r0, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 80462B24: stw     r0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8053e5ac(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8053E5AC: lis     r5, -32645
    ctx->gpr[5] = ((u32)(s32)(-32645) << 16);

    // 8053E5B0: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8053E5B4: addi    r5, r5, -28112
    ctx->gpr[5] = ctx->gpr[5] + (u32)(s32)(-28112);

    // 8053E5B8: stw     r5, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[5]);
    }

    // 8053E5BC: stw     r4, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 8053E5C0: stw     r0, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8053E5C4: stw     r0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8053E5C8: stb     r0, 16(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8053E5CC: stb     r0, 17(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(17);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036d430(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036D430: lis     r4, -13311
    ctx->gpr[4] = ((u32)(s32)(-13311) << 16);

    // 8036D434: li      r0, 97
    ctx->gpr[0] = (u32)(s32)(97);

    // 8036D438: stb     r0, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 8036D43C: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036D440: lwz     r5, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8036D444: lwz     r3, 372(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(372);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036D448: stw     r3, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036D44C: sth     r0, 2(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80027d6c(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 80027D6C: psq_l   f0, 0(r4), 0, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 0u, ea, false, 0u, false, 0x80027D6Cu);
        if (ctx->exception) return true;
    }

    // 80027D70: psq_l   f1, 0(r5), 0, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        ppc_psq_load_inline(ctx, 1u, ea, false, 0u, false, 0x80027D70u);
        if (ctx->exception) return true;
    }

    // 80027D74: ps_sub  f2, f0, f1
    ppc_ps_sub_op(ctx, 2, 0, 1);

    // 80027D78: psq_l   f0, 8(r4), 1, 0
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 0u, ea, true, 0u, false, 0x80027D78u);
        if (ctx->exception) return true;
    }

    // 80027D7C: psq_l   f1, 8(r5), 1, 0
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(8);
        ppc_psq_load_inline(ctx, 1u, ea, true, 0u, false, 0x80027D7Cu);
        if (ctx->exception) return true;
    }

    // 80027D80: psq_st   f2, 0(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ppc_psq_store_inline(ctx, 2u, ea, false, 0u, false, 0x80027D80u);
        if (ctx->exception) return true;
    }

    // 80027D84: ps_sub  f2, f0, f1
    ppc_ps_sub_op(ctx, 2, 0, 1);

    // 80027D88: psq_st   f2, 8(r3), 1, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        ppc_psq_store_inline(ctx, 2u, ea, true, 0u, false, 0x80027D88u);
        if (ctx->exception) return true;
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8005e448(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8005E448: lwz     r5, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8005E44C: rlwinm r0, r4, 24, 0, 7
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 24u) & 0xFF000000u;
    }

    // 8005E450: rlwinm r4, r5, 0, 8, 2
    {
        ctx->gpr[4] = dolrecomp_rotl32(ctx->gpr[5], 0u) & 0xE0FFFFFFu;
    }

    // 8005E454: or   r0, r4, r0
    {
        ctx->gpr[0] = ctx->gpr[4] | ctx->gpr[0];
    }

    // 8005E458: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 6;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8005e430(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8005E430: lwz     r5, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8005E434: rlwinm r0, r4, 20, 0, 11
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 20u) & 0xFFF00000u;
    }

    // 8005E438: rlwinm r4, r5, 0, 12, 7
    {
        ctx->gpr[4] = dolrecomp_rotl32(ctx->gpr[5], 0u) & 0xFF0FFFFFu;
    }

    // 8005E43C: or   r0, r4, r0
    {
        ctx->gpr[0] = ctx->gpr[4] | ctx->gpr[0];
    }

    // 8005E440: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 6;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8005e5dc(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8005E5DC: lwz     r5, 1220(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1220);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8005E5E0: lwz     r6, 1212(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1212);
        ctx->gpr[6] = mem_read32(ctx, ea);
    }

    // 8005E5E4: add   r0, r5, r4
    {
        u32 a = ctx->gpr[5];
        u32 b = ctx->gpr[4];
        u32 res = a + b;
        ctx->gpr[0] = res;
    }

    // 8005E5E8: stw     r0, 1220(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1220);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8005E5EC: add   r3, r6, r5
    {
        u32 a = ctx->gpr[6];
        u32 b = ctx->gpr[5];
        u32 res = a + b;
        ctx->gpr[3] = res;
    }

  ctx->downcount -= 6;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80454018(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80454018: lwz     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8045401C: li      r4, 0
    ctx->gpr[4] = (u32)(s32)(0);

    // 80454020: stw     r4, 44(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(44);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 80454024: rlwinm r0, r0, 0, 30, 27
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[0], 0u) & 0xFFFFFFF3u;
    }

    // 80454028: stw     r4, 48(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(48);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[4]);
    }

    // 8045402C: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 7;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8003c0e4(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8003C0E4: lfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 8003C0E8: lwz     r6, 4(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(4);
        ctx->gpr[6] = mem_read32(ctx, ea);
    }

    // 8003C0EC: lwz     r5, 8(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(8);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8003C0F0: lwz     r0, 12(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(12);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8003C0F4: stfs     f0, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 8003C0F8: stw     r6, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[6]);
    }

    // 8003C0FC: stw     r5, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[5]);
    }

    // 8003C100: stw     r0, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8005e460(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8005E460: lwz     r5, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8005E464: rlwinm r0, r4, 29, 0, 2
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 29u) & 0xE0000000u;
    }

    // 8005E468: rlwimi r0, r5, 0, 3, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[5], 0u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x1FFFFFFFu) | (rot & 0x1FFFFFFFu);
    }

    // 8005E46C: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036a140(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036A140: li      r0, 1
    ctx->gpr[0] = (u32)(s32)(1);

    // 8036A144: lis     r6, -14336
    ctx->gpr[6] = ((u32)(s32)(-14336) << 16);

    // 8036A148: rlwimi r6, r3, 2, 20, 29
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 2u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x00000FFCu) | (rot & 0x00000FFCu);
    }

    // 8036A14C: rlwimi r6, r4, 12, 10, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 12u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x003FF000u) | (rot & 0x003FF000u);
    }

    // 8036A150: rlwimi r6, r0, 22, 8, 9
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 22u);
        ctx->gpr[6] = (ctx->gpr[6] & ~0x00C00000u) | (rot & 0x00C00000u);
    }

    // 8036A154: lwz     r0, 0(r6)
    {
        u32 ea = ctx->gpr[6] + (u32)(s32)(0);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036A158: stw     r0, 0(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8004ceb0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8004CEB0: lwz     r3, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8004CEB4: lwz     r3, 16(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8004CEB8: lwz     r3, 140(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(140);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80365f80(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80365F80: lis     r3, -13312
    ctx->gpr[3] = ((u32)(s32)(-13312) << 16);

    // 80365F84: lhz     r0, 20480(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(20480);
        ctx->gpr[0] = mem_read16(ctx, ea);
    }

    // 80365F88: rlwinm r3, r0, 17, 31, 31
    {
        ctx->gpr[3] = dolrecomp_rotl32(ctx->gpr[0], 17u) & 0x00000001u;
    }

  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036f160(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036F160: lwz     r8, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[8] = mem_read32(ctx, ea);
    }

    // 8036F164: addi    r4, r4, 342
    ctx->gpr[4] = ctx->gpr[4] + (u32)(s32)(342);

    // 8036F168: addi    r9, r3, 342
    ctx->gpr[9] = ctx->gpr[3] + (u32)(s32)(342);

    // 8036F16C: lis     r7, -13311
    ctx->gpr[7] = ((u32)(s32)(-13311) << 16);

    // 8036F170: lwz     r0, 328(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(328);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036F174: rlwimi r0, r4, 0, 21, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 0u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x000007FFu) | (rot & 0x000007FFu);
    }

    // 8036F178: rlwimi r0, r9, 12, 9, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[9], 12u);
        ctx->gpr[0] = (ctx->gpr[0] & ~0x007FF000u) | (rot & 0x007FF000u);
    }

    // 8036F17C: stw     r0, 328(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(328);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

    // 8036F180: add   r6, r4, r6
    {
        u32 a = ctx->gpr[4];
        u32 b = ctx->gpr[6];
        u32 res = a + b;
        ctx->gpr[6] = res;
    }

    // 8036F184: add   r3, r9, r5
    {
        u32 a = ctx->gpr[9];
        u32 b = ctx->gpr[5];
        u32 res = a + b;
        ctx->gpr[3] = res;
    }

    // 8036F188: addi    r0, r6, -1
    ctx->gpr[0] = ctx->gpr[6] + (u32)(s32)(-1);

    // 8036F18C: lwz     r5, 332(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(332);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 8036F190: rlwimi r5, r0, 0, 21, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 0u);
        ctx->gpr[5] = (ctx->gpr[5] & ~0x000007FFu) | (rot & 0x000007FFu);
    }

    // 8036F194: addi    r3, r3, -1
    ctx->gpr[3] = ctx->gpr[3] + (u32)(s32)(-1);

    // 8036F198: rlwimi r5, r3, 12, 9, 19
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 12u);
        ctx->gpr[5] = (ctx->gpr[5] & ~0x007FF000u) | (rot & 0x007FF000u);
    }

    // 8036F19C: stw     r5, 332(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(332);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[5]);
    }

    // 8036F1A0: li      r4, 97
    ctx->gpr[4] = (u32)(s32)(97);

    // 8036F1A4: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 8036F1A8: stb     r4, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[4]);
    }

    // 8036F1AC: lwz     r3, 328(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(328);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036F1B0: stw     r3, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036F1B4: stb     r4, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[4]);
    }

    // 8036F1B8: lwz     r3, 332(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(332);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036F1BC: stw     r3, -32768(r7)
    {
        u32 ea = ctx->gpr[7] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 8036F1C0: sth     r0, 2(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 26;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036ab30(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8036AB30: lwz     r8, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[8] = mem_read32(ctx, ea);
    }

    // 8036AB34: li      r7, 0
    ctx->gpr[7] = (u32)(s32)(0);

    // 8036AB38: rlwimi r7, r3, 0, 22, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[3], 0u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x000003FFu) | (rot & 0x000003FFu);
    }

    // 8036AB3C: addi    r0, r5, -1
    ctx->gpr[0] = ctx->gpr[5] + (u32)(s32)(-1);

    // 8036AB40: rlwimi r7, r4, 10, 12, 21
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 10u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0x000FFC00u) | (rot & 0x000FFC00u);
    }

    // 8036AB44: li      r4, 73
    ctx->gpr[4] = (u32)(s32)(73);

    // 8036AB48: li      r3, 0
    ctx->gpr[3] = (u32)(s32)(0);

    // 8036AB4C: rlwimi r3, r0, 0, 22, 31
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 0u);
        ctx->gpr[3] = (ctx->gpr[3] & ~0x000003FFu) | (rot & 0x000003FFu);
    }

    // 8036AB50: rlwimi r7, r4, 24, 0, 7
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[4], 24u);
        ctx->gpr[7] = (ctx->gpr[7] & ~0xFF000000u) | (rot & 0xFF000000u);
    }

    // 8036AB54: addi    r0, r6, -1
    ctx->gpr[0] = ctx->gpr[6] + (u32)(s32)(-1);

    // 8036AB58: stw     r7, 576(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(576);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[7]);
    }

    // 8036AB5C: rlwimi r3, r0, 10, 12, 21
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 10u);
        ctx->gpr[3] = (ctx->gpr[3] & ~0x000FFC00u) | (rot & 0x000FFC00u);
    }

    // 8036AB60: li      r0, 74
    ctx->gpr[0] = (u32)(s32)(74);

    // 8036AB64: rlwimi r3, r0, 24, 0, 7
    {
        u32 rot = dolrecomp_rotl32(ctx->gpr[0], 24u);
        ctx->gpr[3] = (ctx->gpr[3] & ~0xFF000000u) | (rot & 0xFF000000u);
    }

    // 8036AB68: stw     r3, 580(r8)
    {
        u32 ea = ctx->gpr[8] + (u32)(s32)(580);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80108944(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 80108944: stfs     f1, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 80108948: stfs     f2, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 8010894C: stfs     f3, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[3]));
    }

    // 80108950: stfs     f4, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80369fe0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80369FE0: lis     r4, -13311
    ctx->gpr[4] = ((u32)(s32)(-13311) << 16);

    // 80369FE4: li      r0, 97
    ctx->gpr[0] = (u32)(s32)(97);

    // 80369FE8: stb     r0, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write8(ctx, ea, (u8)ctx->gpr[0]);
    }

    // 80369FEC: li      r0, 0
    ctx->gpr[0] = (u32)(s32)(0);

    // 80369FF0: lwz     r5, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[5] = mem_read32(ctx, ea);
    }

    // 80369FF4: lwz     r3, 556(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(556);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 80369FF8: stw     r3, -32768(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(-32768);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[3]);
    }

    // 80369FFC: sth     r0, 2(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(2);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8005e41c(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 8005E41C: lwz     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8005E420: rlwinm r0, r0, 0, 0, 11
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[0], 0u) & 0xFFF00000u;
    }

    // 8005E424: or   r0, r0, r4
    {
        ctx->gpr[0] = ctx->gpr[0] | ctx->gpr[4];
    }

    // 8005E428: stw     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80220c34(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80220C34: lwz     r0, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 80220C38: lwz     r3, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 80220C3C: rlwinm r0, r0, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[0], 2u) & 0xFFFFFFFCu;
    }

    // 80220C40: add   r3, r3, r0
    {
        u32 a = ctx->gpr[3];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[3] = res;
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036f0e0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8036F0E0: lwz     r3, -888(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-888);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

    // 8036F0E4: stfs     f1, 1348(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1348);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 8036F0E8: stfs     f2, 1352(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1352);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 8036F0EC: stfs     f3, 1356(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1356);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[3]));
    }

    // 8036F0F0: stfs     f4, 1360(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1360);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

    // 8036F0F4: stfs     f5, 1364(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1364);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[5]));
    }

    // 8036F0F8: stfs     f6, 1368(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1368);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[6]));
    }

    // 8036F0FC: lwz     r0, 1532(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1532);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 8036F100: oris    r0, r0, 0x1000
    ctx->gpr[0] = ctx->gpr[0] | (0x1000u << 16);

    // 8036F104: stw     r0, 1532(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(1532);
        colors_hle_lin_write32(ctx, ea, (u32)ctx->gpr[0]);
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_8036b600(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 8036B600: stfs     f1, 16(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 8036B604: stfs     f2, 20(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(20);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 8036B608: stfs     f3, 24(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[3]));
    }

    // 8036B60C: stfs     f4, 28(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(28);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

    // 8036B610: stfs     f5, 32(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[5]));
    }

    // 8036B614: stfs     f6, 36(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(36);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[6]));
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80015be0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80015BE0: rlwinm r0, r4, 2, 0, 29
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[4], 2u) & 0xFFFFFFFCu;
    }

    // 80015BE4: add   r3, r3, r0
    {
        u32 a = ctx->gpr[3];
        u32 b = ctx->gpr[0];
        u32 res = a + b;
        ctx->gpr[3] = res;
    }

    // 80015BE8: lwz     r3, 44(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(44);
        ctx->gpr[3] = mem_read32(ctx, ea);
    }

  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_804855d8(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 804855D8: lwz     r0, 364(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(364);
        ctx->gpr[0] = mem_read32(ctx, ea);
    }

    // 804855DC: and   r3, r0, r4
    {
        ctx->gpr[3] = ctx->gpr[0] & ctx->gpr[4];
    }

  ctx->downcount -= 3;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_803482b0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
  if (!(ctx->hid2 & PPC_HID2_LSQE))
    return false;
    // 803482B0: lfs     f0, -1492(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-1492);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 803482B4: lfs     f4, -1496(r2)
    {
        u32 ea = ctx->gpr[2] + (u32)(s32)(-1496);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[4] = value;
        ctx->ps1[4] = value;
    }

    // 803482B8: stfs     f1, 12(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(12);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 803482BC: stfs     f2, 28(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(28);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[2]));
    }

    // 803482C0: psq_st   f0, 4(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        ppc_psq_store_inline(ctx, 0u, ea, false, 0u, false, 0x803482C0u);
        if (ctx->exception) return true;
    }

    // 803482C4: psq_st   f0, 32(r3), 0, 0
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(32);
        ppc_psq_store_inline(ctx, 0u, ea, false, 0u, false, 0x803482C4u);
        if (ctx->exception) return true;
    }

    // 803482C8: stfs     f0, 16(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(16);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 803482CC: stfs     f4, 20(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(20);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

    // 803482D0: stfs     f0, 24(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(24);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 803482D4: stfs     f4, 40(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(40);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

    // 803482D8: stfs     f3, 44(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(44);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[3]));
    }

    // 803482DC: stfs     f4, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[4]));
    }

  ctx->downcount -= 0;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_805e3ac0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 805E3AC0: lis     r5, -32635
    ctx->gpr[5] = ((u32)(s32)(-32635) << 16);

    // 805E3AC4: lfs     f1, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

    // 805E3AC8: lfs     f0, 4704(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4704);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3ACC: addi    r5, r5, 4704
    ctx->gpr[5] = ctx->gpr[5] + (u32)(s32)(4704);

    // 805E3AD0: fmuls   f0, f1, f0
    ppc_fmuls(ctx, 0, 1, 0);

    // 805E3AD4: stfs     f0, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

    // 805E3AD8: lfs     f1, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[1] = value;
        ctx->ps1[1] = value;
    }

    // 805E3ADC: lfs     f0, 4(r5)
    {
        u32 ea = ctx->gpr[5] + (u32)(s32)(4);
        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));
        ctx->fpr[0] = value;
        ctx->ps1[0] = value;
    }

    // 805E3AE0: fmuls   f0, f1, f0
    ppc_fmuls(ctx, 0, 1, 0);

    // 805E3AE4: stfs     f0, 0(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[0]));
    }

  ctx->downcount -= 11;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80045bfc(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (g_ppc_lazy_fp_enabled && !(ctx->msr & PPC_MSR_FP))
    return false;
    // 80045BFC: stfs     f1, 0(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(0);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 80045C00: stfs     f1, 4(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(4);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

    // 80045C04: stfs     f1, 8(r3)
    {
        u32 ea = ctx->gpr[3] + (u32)(s32)(8);
        colors_hle_lin_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[1]));
    }

  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static bool colors_hle_lin_80365fc0(CPUState* cpu)
{
  CPUState* ctx = cpu;
    // 80365FC0: lis     r4, -13312
    ctx->gpr[4] = ((u32)(s32)(-13312) << 16);

    // 80365FC4: rlwinm r0, r3, 16, 16, 31
    {
        ctx->gpr[0] = dolrecomp_rotl32(ctx->gpr[3], 16u) & 0x0000FFFFu;
    }

    // 80365FC8: sth     r0, 20480(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(20480);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[0]);
    }

    // 80365FCC: sth     r3, 20482(r4)
    {
        u32 ea = ctx->gpr[4] + (u32)(s32)(20482);
        colors_hle_lin_write16(ctx, ea, (u16)ctx->gpr[3]);
    }

  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static const struct { u32 address; ColorsSdkHleHandler fn; } s_sdk_hle_linear_registry[] = {
  { 0x8036d640u, colors_hle_lin_8036d640 },
  { 0x8036ee60u, colors_hle_lin_8036ee60 },
  { 0x803690e0u, colors_hle_lin_803690e0 },
  { 0x80369a90u, colors_hle_lin_80369a90 },
  { 0x805a7f30u, colors_hle_lin_805a7f30 },
  { 0x8036dfd0u, colors_hle_lin_8036dfd0 },
  { 0x8036e0c0u, colors_hle_lin_8036e0c0 },
  { 0x8036f260u, colors_hle_lin_8036f260 },
  { 0x8036e080u, colors_hle_lin_8036e080 },
  { 0x8036bce0u, colors_hle_lin_8036bce0 },
  { 0x8036a8b0u, colors_hle_lin_8036a8b0 },
  { 0x8036d540u, colors_hle_lin_8036d540 },
  { 0x8036d380u, colors_hle_lin_8036d380 },
  { 0x8036d500u, colors_hle_lin_8036d500 },
  { 0x8036a920u, colors_hle_lin_8036a920 },
  { 0x8036a8f0u, colors_hle_lin_8036a8f0 },
  { 0x8036ef30u, colors_hle_lin_8036ef30 },
  { 0x8036db00u, colors_hle_lin_8036db00 },
  { 0x8036d810u, colors_hle_lin_8036d810 },
  { 0x8036ee10u, colors_hle_lin_8036ee10 },
  { 0x8036d8d0u, colors_hle_lin_8036d8d0 },
  { 0x80191f1cu, colors_hle_lin_80191f1c },
  { 0x8036b920u, colors_hle_lin_8036b920 },
  { 0x80348b30u, colors_hle_lin_80348b30 },
  { 0x8036b940u, colors_hle_lin_8036b940 },
  { 0x800197b4u, colors_hle_lin_800197b4 },
  { 0x805c0240u, colors_hle_lin_805c0240 },
  { 0x803488a0u, colors_hle_lin_803488a0 },
  { 0x805a82a0u, colors_hle_lin_805a82a0 },
  { 0x805c02a0u, colors_hle_lin_805c02a0 },
  { 0x805e3a6cu, colors_hle_lin_805e3a6c },
  { 0x805e3a88u, colors_hle_lin_805e3a88 },
  { 0x8036b900u, colors_hle_lin_8036b900 },
  { 0x8036ba80u, colors_hle_lin_8036ba80 },
  { 0x8036baa0u, colors_hle_lin_8036baa0 },
  { 0x80348b60u, colors_hle_lin_80348b60 },
  { 0x80047784u, colors_hle_lin_80047784 },
  { 0x8036eef0u, colors_hle_lin_8036eef0 },
  { 0x805e3b4cu, colors_hle_lin_805e3b4c },
  { 0x80462b0cu, colors_hle_lin_80462b0c },
  { 0x8053e5acu, colors_hle_lin_8053e5ac },
  { 0x8036d430u, colors_hle_lin_8036d430 },
  { 0x80027d6cu, colors_hle_lin_80027d6c },
  { 0x8005e448u, colors_hle_lin_8005e448 },
  { 0x8005e430u, colors_hle_lin_8005e430 },
  { 0x8005e5dcu, colors_hle_lin_8005e5dc },
  { 0x80454018u, colors_hle_lin_80454018 },
  { 0x8003c0e4u, colors_hle_lin_8003c0e4 },
  { 0x8005e460u, colors_hle_lin_8005e460 },
  { 0x8036a140u, colors_hle_lin_8036a140 },
  { 0x8004ceb0u, colors_hle_lin_8004ceb0 },
  { 0x80365f80u, colors_hle_lin_80365f80 },
  { 0x8036f160u, colors_hle_lin_8036f160 },
  { 0x8036ab30u, colors_hle_lin_8036ab30 },
  { 0x80108944u, colors_hle_lin_80108944 },
  { 0x80369fe0u, colors_hle_lin_80369fe0 },
  { 0x8005e41cu, colors_hle_lin_8005e41c },
  { 0x80220c34u, colors_hle_lin_80220c34 },
  { 0x8036f0e0u, colors_hle_lin_8036f0e0 },
  { 0x8036b600u, colors_hle_lin_8036b600 },
  { 0x80015be0u, colors_hle_lin_80015be0 },
  { 0x804855d8u, colors_hle_lin_804855d8 },
  { 0x803482b0u, colors_hle_lin_803482b0 },
  { 0x805e3ac0u, colors_hle_lin_805e3ac0 },
  { 0x80045bfcu, colors_hle_lin_80045bfc },
  { 0x80365fc0u, colors_hle_lin_80365fc0 },
};
