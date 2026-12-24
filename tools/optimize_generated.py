#!/usr/bin/env python3
"""Optimize staged DolRecomp C output for the ColorsRecomp native module.

The generated chunk C code updates ctx->downcount and ctx->pc in memory for
every guest instruction and stores every CPython-visible register result in
memory.  This pass applies two semantics-preserving rewrites to the staged
(not the source-controlled) copy of the generated output:

  * Keep the downcount accumulator in a local (_dc) for the duration of each
    generated chunk function and synchronize it at exits / local loop helpers.
  * Drop per-instruction ctx->pc stores that are immediately followed by
    straight-line code; branch/call/exception exits keep their pc updates.
  * Replace the generated single-float bit-conversion helpers with fast paths
    for normal values while keeping the exact slow path.

The pass is idempotent and only touches files under the build staging
directory.
"""

import hashlib
import os
import re
import shutil
import sys

CHUNK_MARKER = "// colors-opt: generated chunk transform v10"
HEADER_MARKER = "// colors-opt: generated float conversion fast path v10"
POST_MARKER = "// colors-opt: generated post transform v2"

FUNC_RE = re.compile(
    r"(?m)^(static void loop_[0-9A-Fa-f]+\(CPUState\* ctx\) \{|"
    r"void func_[0-9A-Fa-f]+\(CPUState\* ctx\) \{)\n"
)


def _load_hle_entries() -> dict:
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    entries = {}
    specs = [
        (os.path.join(repo, "src", "module", "batch_dispatch.c"), "s_sdk_hle_registry"),
        (os.path.join(repo, "src", "module", "sdk_hle_linear.inc"), "s_sdk_hle_linear_registry"),
    ]
    for path, symbol in specs:
        try:
            text = open(path, "r", encoding="utf-8", errors="surrogateescape").read()
        except OSError:
            continue
        idx = text.find(symbol + "[] = {")
        if idx < 0:
            continue
        end = text.find("};", idx)
        if end < 0:
            continue
        for m in re.finditer(
                r"\{\s*0x([0-9A-Fa-f]+)u\s*,\s*([A-Za-z0-9_]+)\s*\}",
                text[idx:end]):
            entries[int(m.group(1), 16)] = m.group(2)
    return entries


HLE_FUNCTIONS = _load_hle_entries()
HLE_ADDRESSES = set(HLE_FUNCTIONS)

CHUNK_BASE = 0x800113C0
CHUNK_SPAN = 0x00701240
CHUNK_SIZE = 0x00004000
LOW_CODE_START = 0x80004000
LOW_CODE_END = 0x80006720

# Guest PCs that can enter a chunk other than through an in-chunk goto.
# Populated once from all staged chunks before transforming so cross-chunk
# calls/returns and indirect-call targets stay dispatchable.  Anything rare
# that is missed falls back to the single-step interpreter in the default
# switch arm, preserving semantics at interpreter speed.
ENTRY_ADDRESSES = set()
FULL_SWITCH_CHUNKS = set()

# Guest PCs at which the chassis/batcher must regain control so the runtime
# can fast-forward kernel idle.  Calls whose continuation is such a PC must not
# be fused into a direct in-chunk call, or that hand-off is skipped.
DISPATCH_HANDOFF_PCS = {0x803EBF50}

# High-level renderer entries intercepted by src/module/render_hle.c.  Their
# calls are wrapped so a compiled draw can be replayed natively or, on a miss,
# executed once under the memory-write journal and GX capture hooks.
RENDER_HLE_ADDRESSES = {0x805AC270}


def _collect_entry_addresses(chunks_dir: str) -> None:
    ENTRY_ADDRESSES.clear()
    FULL_SWITCH_CHUNKS.clear()
    if not os.path.isdir(chunks_dir):
        return
    for name in sorted(os.listdir(chunks_dir)):
        if not name.endswith(".c"):
            continue
        path = os.path.join(chunks_dir, name)
        text = open(path, "r", encoding="utf-8", errors="surrogateescape").read()
        m = re.search(r"(?m)^void func_([0-9A-Fa-f]{8})\(CPUState\* ctx\) \{", text)
        base = int(m.group(1), 16) if m else 0
        if base and (base < CHUNK_BASE or base >= CHUNK_BASE + CHUNK_SPAN):
            FULL_SWITCH_CHUNKS.add(base)
        # After the straight-line pc-store pass, remaining pc/lr stores are
        # real dispatch boundaries: cross-chunk jumps/calls and return sites.
        for m in re.finditer(r"ctx->(?:pc|lr)\s*=\s*0x([0-9A-Fa-f]+)u?;", text):
            ENTRY_ADDRESSES.add(int(m.group(1), 16))
        for m in re.finditer(
                r"// [0-9A-Fa-f]{8}: (?:b|bl|bc[a-z]*)\s+[^\n]*?0x([0-9A-Fa-f]{8})",
                text):
            ENTRY_ADDRESSES.add(int(m.group(1), 16))
        for m in re.finditer(
                r"// ([0-9A-Fa-f]{8}): (?:stwu\s+r1,|mflr\s+r0\b)", text):
            ENTRY_ADDRESSES.add(int(m.group(1), 16))
        # Instructions that may raise a guest exception can return to the
        # faulting instruction (lazy FP) or fall through to the next
        # instruction after the interpreter single-step; keep both dispatch
        # targets in the chunk entry switch instead of taking the slow
        # default fallback path.
        for m in re.finditer(
                r"(?m)^label_([0-9A-Fa-f]{8}):\n(.*?)(?=^label_|\Z)",
                text, re.S):
            addr = int(m.group(1), 16)
            body = m.group(2)
            if ("ppc_fallback_instruction(ctx, 0x" in body or
                    "ppc_system_call_exception(ctx," in body):
                ENTRY_ADDRESSES.add(addr + 4)
        # Function/callback entries normally follow a return/branch tail or
        # alignment/embedded-data padding (they may never appear in a direct
        # bl literal).  Keep those labels dispatchable.
        prev_op = None
        prev_data = False
        for m in re.finditer(r"// ([0-9A-Fa-f]{8}): ([^\n]*)", text):
            addr = int(m.group(1), 16)
            instr = m.group(2).strip()
            op = instr.split()[0] if instr else ""
            if prev_op in ("blr", "b", "bctr", "bcctr") or prev_data:
                ENTRY_ADDRESSES.add(addr)
            prev_data = instr.startswith(".long")
            prev_op = op


def _trim_switches(root: str) -> None:
    chunks = os.path.join(root, "chunks")
    if not os.path.isdir(chunks):
        return
    _collect_entry_addresses(chunks)
    fallback_tpl = """    default: {{
        const u32 _fpc = ctx->pc;
        if (_fpc - 0x{base:08X}u < 0x00004000u) {{
            const u32 _fraw = mem_read32(ctx, _fpc);
            ctx->downcount = _dc;
            ppc_fallback_instruction(ctx, _fraw, _fpc);
            _dc = ctx->downcount;
        }}
        {{ ctx->downcount = _dc; return; }}
    }}"""
    default_pat = "    default: { ctx->downcount = _dc; return; }"
    for name in sorted(os.listdir(chunks)):
        if not name.endswith(".c"):
            continue
        path = os.path.join(chunks, name)
        src = open(path, "r", encoding="utf-8", errors="surrogateescape").read()
        if CHUNK_MARKER not in src:
            continue
        own_match = re.search(
            r"(?m)^void func_([0-9A-Fa-f]{8})\(CPUState\* ctx\) \{", src)
        own_base = int(own_match.group(1), 16) if own_match else 0
        # Goto targets inside the main function body (skip switch cases).
        m = re.search(
            r"(?m)^void func_[0-9A-Fa-f]{8}\(CPUState\* ctx\) \{\n", src)
        if not m:
            continue
        depth = 1
        i = m.end()
        while i < len(src):
            if src[i] == "{":
                depth += 1
            elif src[i] == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        if depth != 0:
            continue
        head, body, tail = src[:m.end()], src[m.end():i], src[i:]
        keep_labels = set()
        for line in body.splitlines():
            if re.match(r"^\s*case 0x[0-9A-Fa-f]{8}u: goto label_", line):
                continue
            keep_labels.update(
                re.findall(r"goto label_([0-9A-Fa-f]{8})", line))
        for addr in ENTRY_ADDRESSES:
            if own_base <= addr < own_base + CHUNK_SIZE:
                keep_labels.add(f"{addr:08X}")
        if own_base:
            keep_labels.add(f"{own_base:08X}")
        full = (own_base in FULL_SWITCH_CHUNKS or
                own_base < CHUNK_BASE or own_base >= CHUNK_BASE + CHUNK_SPAN)
        kept = []
        for line in body.splitlines():
            mcase = re.match(
                r"^\s*case 0x([0-9A-Fa-f]{8})u: goto label_([0-9A-Fa-f]{8});$",
                line)
            if mcase and not full:
                if mcase.group(1).upper() not in keep_labels:
                    continue
            kept.append(line)
        new_body = "\n".join(kept)
        if body.endswith("\n"):
            new_body += "\n"
        new_body = new_body.replace(default_pat, fallback_tpl.format(base=own_base))
        new_src = head + new_body + tail
        if new_src != src:
            open(path, "w", encoding="utf-8", errors="surrogateescape").write(new_src)


def _direct_chunk_call_target(target: int):
    if LOW_CODE_START <= target < LOW_CODE_END:
        if target == 0x800043C4:
            return None
        return 0x80004000
    if CHUNK_BASE <= target < CHUNK_BASE + CHUNK_SPAN:
        # Keep CPK/audio HLE entry pages on the normal dispatch path.
        if (0x80545000 <= target < 0x80557000 or
                0x805ED000 <= target < 0x805EE000 or
                0x805FD000 <= target < 0x80601000):
            return None
        return CHUNK_BASE + ((target - CHUNK_BASE) // CHUNK_SIZE) * CHUNK_SIZE
    return None


def transform_chunk(src: str) -> str:
    if CHUNK_MARKER in src or "s64 _dc = ctx->downcount;" in src:
        return src
    out = [CHUNK_MARKER + "\n"]
    pos = 0
    for m in FUNC_RE.finditer(src):
        out.append(src[pos:m.start()])
        body_start = m.end()
        depth = 1
        i = body_start
        while i < len(src):
            c = src[i]
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        if depth != 0:
            raise RuntimeError("unbalanced braces in generated function")
        header = src[m.start():m.end()]
        body = src[body_start:i]

        # Local downcount accumulator (timebase is derived on demand by
        # handlers / ppc_mftb from the batch base and synchronized count).
        body = "    s64 _dc = ctx->downcount;\n" + body
        body = body.replace("ctx->downcount -=", "_dc -=")
        body = body.replace(
            "ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET",
            "_dc <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET",
        )

        # Keep local loop helpers and fallback instructions coherent with _dc.
        body = re.sub(
            r"^    (loop_[0-9A-Fa-f]+\(ctx\);)$",
            "    ctx->downcount = _dc;\n    \\1\n    _dc = ctx->downcount;",
            body,
            flags=re.M,
        )
        body = re.sub(
            r"^    (ppc_fallback_instruction\(ctx, [^;]+\);)$",
            "    ctx->downcount = _dc;\n    \\1\n    _dc = ctx->downcount;",
            body,
            flags=re.M,
        )

        # Synchronize the lazy timebase before any generated mftb helper call.
        body = re.sub(
            r"^([ \t]*)(.*ppc_mftb\(ctx, [^;]+;)$",
            "    ctx->downcount = _dc;\n"
            "    ctx->timebase = colors_batch_current_timebase(ctx);\n"
            r"\1\2",
            body,
            flags=re.M,
        )

        # Flush the accumulator on every return (braced so single-statement
        # guards such as `if (ctx->exception) return;` stay conditional).
        body = re.sub(
            r"(?<![A-Za-z0-9_])return;",
            "{ ctx->downcount = _dc; return; }",
            body,
        )

        # Drop redundant per-instruction pc stores in straight-line code.
        lines = body.split("\n")
        kept = []
        for idx, line in enumerate(lines):
            if re.match(r"^    ctx->pc = 0x[0-9A-F]+u;$", line):
                j = idx + 1
                while j < len(lines) and lines[j].strip() == "":
                    j += 1
                nxt = lines[j].strip() if j < len(lines) else ""
                if nxt.startswith("//") or nxt.startswith("_dc -="):
                    continue
            kept.append(line)
        body = "\n".join(kept)

        # Inline the common non-NaN float compare path.
        body = re.sub(r"\bppc_fcmp\(ctx,", "dolrecomp_fcmp_inline(ctx,", body)

        # Turn cross-chunk calls into direct calls where safe: SDK HLE entries
        # via the module HLE dispatcher, and regular guest functions by calling
        # the target chunk function with a bounded host recursion depth.
        if HLE_ADDRESSES:
            own_match = re.search(
                r"(?m)^void func_([0-9A-Fa-f]{8})\(CPUState\* ctx\) \{", src)
            own_chunk = int(own_match.group(1), 16) if own_match else 0

            def _rewrite_call(m):
                target = int(m.group(2), 16)
                ret = m.group(3)
                if int(ret, 16) in DISPATCH_HANDOFF_PCS:
                    return m.group(0)
                if f"label_{ret.upper()}:" not in body:
                    return m.group(0)
                if target in RENDER_HLE_ADDRESSES:
                    chunk_target = _direct_chunk_call_target(target)
                    if chunk_target is not None and chunk_target != own_chunk:
                        return (
                            f"    // {m.group(1)}: bl      0x{m.group(2)}\n"
                            "    {\n"
                            f"            ctx->lr = 0x{ret}u;\n"
                            f"            ctx->pc = 0x{m.group(2)}u;\n"
                            "            ctx->downcount = _dc;\n"
                            f"            if (colors_render_hle_try_call(ctx, 0x{m.group(2)}u)) {{\n"
                            "                _dc = ctx->downcount;\n"
                            "                ctx->pc = ctx->lr & ~3u;\n"
                            f"                goto label_{ret.upper()};\n"
                            "            }\n"
                            "            if (colors_hle_direct_enabled && dolrecomp_call_depth < 64u) {\n"
                            "                ++dolrecomp_call_depth;\n"
                            f"                colors_render_hle_guest_begin(ctx, 0x{m.group(2)}u);\n"
                            f"                func_{chunk_target:08X}(ctx);\n"
                            "                --dolrecomp_call_depth;\n"
                            "                _dc = ctx->downcount;\n"
                            "                const bool _render_ok =\n"
                            f"                    (ctx->pc == 0x{ret}u && ctx->exception == 0u &&\n"
                            "                     g_batch_slow == 0);\n"
                            f"                colors_render_hle_guest_end(ctx, 0x{m.group(2)}u, _render_ok);\n"
                            "                if (_render_ok) {\n"
                            f"                    goto label_{ret.upper()};\n"
                            "                }\n"
                            "            }\n"
                            "            { ctx->downcount = _dc; return; }\n"
                            "    }"
                        )
                    # Fall through to the normal dispatch path if the chunk
                    # layout cannot be called directly.
                if target in HLE_ADDRESSES:
                    fn = HLE_FUNCTIONS.get(target)
                    if fn:
                        return (
                            f"    // {m.group(1)}: bl      0x{m.group(2)}\n"
                            "    {\n"
                            f"            ctx->lr = 0x{ret}u;\n"
                            "            ctx->downcount = _dc;\n"
                            f"            const bool _hok = {fn}(ctx);\n"
                            "            _dc = ctx->downcount;\n"
                            "            if (_hok) {\n"
                            "                ctx->pc = ctx->lr & ~3u;\n"
                            "                if (ctx->exception == 0u && g_batch_slow == 0)\n"
                            f"                    goto label_{ret.upper()};\n"
                            "            } else {\n"
                            f"                ctx->pc = 0x{m.group(2)}u;\n"
                            "            }\n"
                            "            { ctx->downcount = _dc; return; }\n"
                            "    }"
                        )
                chunk_target = _direct_chunk_call_target(target)
                if chunk_target is None or chunk_target == own_chunk:
                    return m.group(0)
                return (
                    f"    // {m.group(1)}: bl      0x{m.group(2)}\n"
                    "    {\n"
                    f"            ctx->lr = 0x{ret}u;\n"
                    f"            ctx->pc = 0x{m.group(2)}u;\n"
                    "            ctx->downcount = _dc;\n"
                    "            if (colors_hle_direct_enabled && dolrecomp_call_depth < 64u) {\n"
                    "                ++dolrecomp_call_depth;\n"
                    f"                func_{chunk_target:08X}(ctx);\n"
                    "                --dolrecomp_call_depth;\n"
                    "                _dc = ctx->downcount;\n"
                    f"                if (ctx->pc == 0x{ret}u && ctx->exception == 0u &&\n"
                    "                    g_batch_slow == 0) {\n"
                    f"                    goto label_{ret.upper()};\n"
                    "                }\n"
                    "            }\n"
                    "            { ctx->downcount = _dc; return; }\n"
                    "    }"
                )

            body = re.sub(
                r"(?m)^    // ([0-9A-F]{8}): bl      0x([0-9A-F]{8})\n"
                r"    \{\n"
                r"            ctx->lr = 0x([0-9A-F]{8})u;\n"
                r"            ctx->pc = 0x([0-9A-F]{8})u;\n"
                r"            \{ ctx->downcount = _dc; return; \}\n"
                r"    \}",
                _rewrite_call,
                body,
            )

            def _rewrite_tail(m):
                target = int(m.group(2), 16)
                if target in HLE_ADDRESSES:
                    fn = HLE_FUNCTIONS.get(target)
                    if fn:
                        return (
                            f"    // {m.group(1)}: b       0x{m.group(2)}\n"
                            "    {\n"
                            "            ctx->downcount = _dc;\n"
                            f"            const bool _hok = {fn}(ctx);\n"
                            "            _dc = ctx->downcount;\n"
                            "            if (_hok) ctx->pc = ctx->lr & ~3u;\n"
                            f"            else ctx->pc = 0x{m.group(2)}u;\n"
                            "            { ctx->downcount = _dc; return; }\n"
                            "    }"
                        )
                chunk_target = _direct_chunk_call_target(target)
                if chunk_target is None or chunk_target == own_chunk:
                    return m.group(0)
                return (
                    f"    // {m.group(1)}: b       0x{m.group(2)}\n"
                    "    {\n"
                    f"            ctx->pc = 0x{m.group(2)}u;\n"
                    "            ctx->downcount = _dc;\n"
                    "            if (colors_hle_direct_enabled && dolrecomp_call_depth < 64u) {\n"
                    "                ++dolrecomp_call_depth;\n"
                    f"                func_{chunk_target:08X}(ctx);\n"
                    "                --dolrecomp_call_depth;\n"
                    "                _dc = ctx->downcount;\n"
                    "            }\n"
                    "            { ctx->downcount = _dc; return; }\n"
                    "    }"
                )

            body = re.sub(
                r"(?m)^    // ([0-9A-F]{8}): b       0x([0-9A-F]{8})\n"
                r"    \{\n"
                r"            ctx->pc = 0x([0-9A-F]{8})u;\n"
                r"            \{ ctx->downcount = _dc; return; \}\n"
                r"    \}",
                _rewrite_tail,
                body,
            )
            # Same-chunk calls are emitted as a direct goto label block by
            # DolRecomp.  Route those through native HLE handlers too.
            def _rewrite_local_call(m):
                target = int(m.group(2), 16)
                ret = m.group(3)
                if target not in HLE_ADDRESSES:
                    return m.group(0)
                fn = HLE_FUNCTIONS.get(target)
                if not fn:
                    return m.group(0)
                return (
                    f"    // {m.group(1)}: bl      0x{m.group(2)}\n"
                    "    {\n"
                    f"            ctx->lr = 0x{ret}u;\n"
                    "            ctx->downcount = _dc;\n"
                    f"            const bool _hok = {fn}(ctx);\n"
                    "            _dc = ctx->downcount;\n"
                    "            if (_hok) {\n"
                    "                ctx->pc = ctx->lr & ~3u;\n"
                    "                if (ctx->exception == 0u && g_batch_slow == 0)\n"
                    f"                    goto label_{ret.upper()};\n"
                    "            } else {\n"
                    f"                ctx->pc = 0x{m.group(2)}u;\n"
                    "            }\n"
                    "            { ctx->downcount = _dc; return; }\n"
                    "    }"
                )

            body = re.sub(
                r"(?m)^    // ([0-9A-F]{8}): bl      0x([0-9A-F]{8})\n"
                r"    \{\n"
                r"            ctx->lr = 0x([0-9A-F]{8})u;\n"
                r"            if \(_dc <= -\(s64\)DOLRECOMP_C_LOOP_CYCLE_BUDGET\) \{\n"
                r"                ctx->pc = 0x[0-9A-F]{8}u;\n"
                r"                \{ ctx->downcount = _dc; return; \}\n"
                r"            \}\n"
                r"            goto label_[0-9A-F]{8};\n"
                r"    \}",
                _rewrite_local_call,
                body,
            )


        # Implicit fallthrough exits (all chunk function tails).
        out.append(header + body + "    ctx->downcount = _dc;\n}")
        pos = i + 1
    out.append(src[pos:])
    result = "".join(out)
    if "ctx->downcount -=" in result:
        raise RuntimeError("leftover downcount decrement")
    return result


# ---------------------------------------------------------------------------
# Extended generated-code optimizations (stack window, fast paired/single FP
# inline paths, hoisted lazy-FP checks, CR shadow, dense entry switches).
# ---------------------------------------------------------------------------

_FAST_FP_RENAMES = {
    'ppc_fmuls': 'dolrecomp_fmuls_fast',
    'ppc_fadds': 'dolrecomp_fadds_fast',
    'ppc_fsubs': 'dolrecomp_fsubs_fast',
    'ppc_ps_add_op': 'dolrecomp_ps_add_fast',
    'ppc_ps_sub_op': 'dolrecomp_ps_sub_fast',
    'ppc_ps_mul_op': 'dolrecomp_ps_mul_fast',
    'ppc_ps_muls0': 'dolrecomp_ps_muls0_fast',
    'ppc_ps_madd_op': 'dolrecomp_ps_madd_fast',
    'ppc_ps_madds0': 'dolrecomp_ps_madds0_fast',
    'ppc_ps_madds1': 'dolrecomp_ps_madds1_fast',
    'ppc_ps_sum0': 'dolrecomp_ps_sum0_fast',
}


def _apply_sp_window(src: str) -> str:
    offs = [int(x) for x in re.findall(
        r'u32 ea = ctx->gpr\[1\] \+ \(u32\)\(s32\)\((-?\d+)\);', src)]
    if not offs:
        return src
    minoff = min(offs)
    maxoff = max(offs)
    span = (maxoff - minoff) + 8
    block_re = re.compile(
        r'(?m)^    \{\n        u32 ea = ctx->gpr\[1\] \+ \(u32\)\(s32\)\((-?\d+)\);\n(.*?)\n    \}',
        re.S)
    stats = [0]

    def block_repl(m):
        off = int(m.group(1))
        body = m.group(2)
        if ('ea +=' in body or 'ea =' in body or
                ('mem_read' not in body and 'mem_write' not in body and
                 'ppc_psq' not in body)):
            return m.group(0)
        diff = off - minoff
        prep = (f'        u8* _sp_ea = _sp;\n'
                f'        const u32 _sp_cur = ctx->gpr[1];\n'
                f'        if (__builtin_expect(_sp_key != _sp_cur, 0)) {{\n'
                f'            _sp_key = _sp_cur;\n'
                f'            _sp = dolrecomp_sp_window(ctx, _sp_cur, {minoff}, {span}u);\n'
                f'        }}\n'
                f'        _sp_ea = _sp ? _sp + {diff} : NULL;')
        nb = body
        n = 0
        for sz in ('8', '16', '32', '64'):
            nb, k = re.subn(rf'\bmem_read{sz}\(ctx, ea\)',
                            f'dolrecomp_sp_read{sz}(ctx, _sp_ea, ea)', nb)
            n += k
            nb, k = re.subn(rf'\bmem_write{sz}\(ctx, ea, ([^;]*)\);',
                            rf'dolrecomp_sp_write{sz}(ctx, _sp_ea, ea, \1);', nb)
            n += k
        nb, k = re.subn(r'\bppc_psq_load_inline\(ctx, ',
                        'dolrecomp_sp_psq_load(ctx, _sp_ea, ', nb)
        n += k
        nb, k = re.subn(r'\bppc_psq_store_inline\(ctx, ',
                        'dolrecomp_sp_psq_store(ctx, _sp_ea, ', nb)
        n += k
        if n == 0:
            return m.group(0)
        stats[0] += 1
        return (f'    {{\n        u32 ea = ctx->gpr[1] + (u32)(s32)({off});\n'
                f'{prep}\n{nb}\n    }}')

    new = block_re.sub(block_repl, src)
    if stats[0]:
        decl = '    u32 _sp_key = 0xFFFFFFFFu;\n    u8* _sp = NULL;\n'
        new = re.sub(r'(?m)^(    s64 _dc = ctx->downcount;\n)',
                     r'\1' + decl, new)
    return new


def _apply_fast_fp(src: str) -> str:
    for a, b in _FAST_FP_RENAMES.items():
        src = re.sub(r'\b' + a + r'\(', b + '(', src)
    return src


def _hoist_fp_availability(src: str) -> str:
    lines = src.splitlines(keepends=True)
    # Switch cases are alternative chunk entry points, not in-function
    # control-flow predecessors; entering a label through the dispatch switch
    # does not inherit a prior FP-availability check.
    full = ''.join(l for l in lines if not re.match(r'^\s*case 0x[0-9A-Fa-f]+u:', l))
    refl = set(re.findall(r'goto label_([0-9A-F]{8})', full))
    out = []
    fp_ok = False
    for line in lines:
        if re.match(r'^(static void loop_|void func_)', line):
            fp_ok = False
        m = re.match(r'^label_([0-9A-F]{8}):', line)
        if m and m.group(1) in refl:
            fp_ok = False
        if ('ppc_fp_available_inline(ctx,' in line and
                line.lstrip().startswith('if (!ppc_fp_available_inline')):
            if fp_ok:
                continue
            fp_ok = True
            out.append(line)
            continue
        out.append(line)
        stripped = line.strip()
        if ('goto label_' in stripped or stripped.startswith('return') or
                'ctx->pc =' in stripped or 'ctx->lr =' in stripped or
                'ppc_fallback_instruction' in stripped or
                'colors_hle_' in stripped or
                re.search(r'\bfunc_[0-9A-F]{8}\(', stripped) or
                re.search(r'\bloop_[0-9A-Fa-f]+\(', stripped) or
                'ctx->msr' in stripped or 'ppc_mtmsr' in stripped or
                'ppc_rfi' in stripped):
            fp_ok = False
        if ('_hok' in stripped or 'ctx->downcount = _dc;' in stripped):
            fp_ok = False
    return ''.join(out)


def _apply_cr_cache(src: str) -> str:
    # fcmp inline calls use the cached CR register.
    src = re.sub(r'\bdolrecomp_fcmp_inline\(ctx, ',
                 'dolrecomp_fcmp_inline_cr(ctx, &_cr, ', src)
    # All straight-line CR reads/writes in the body use the shadow register.
    src = src.replace('ctx->cr', '_cr')
    # Initialize the local CR shadow in every generated function.
    src = re.sub(r'(?m)^(    s64 _dc = ctx->downcount;\n)',
                 r'\1    u32 _cr = ctx->cr;\n', src)
    # exits flush the shadow
    src = src.replace('{ ctx->downcount = _dc; return; }',
                      '{ ctx->cr = _cr; ctx->downcount = _dc; return; }')
    src = src.replace('{ _cr = _cr; ctx->downcount = _dc; return; }',
                      '{ ctx->cr = _cr; ctx->downcount = _dc; return; }')
    # HLE handlers do not read or write CR; no shadow sync is needed.
    # direct guest function calls (including render-HLE wrapper calls)
    src = re.sub(r'(?m)^([ \t]*)(func_[0-9A-F]{8}\(ctx\);)$',
                 r'\1ctx->cr = _cr;\n\1\2\n\1_cr = ctx->cr;', src)
    # loop helper calls (3-line pattern with downcount sync)
    src = re.sub(
        r'(?m)^([ \t]*)(ctx->downcount = _dc;\n)([ \t]*)(loop_[0-9A-Fa-f]+\(ctx\);\n)([ \t]*)(_dc = ctx->downcount;)',
        r'\1ctx->cr = _cr;\n\1\2\3\4\5\6\n\5_cr = ctx->cr;', src)
    # fallback instruction (any indent, sync surrounding downcount lines)
    src = re.sub(
        r'(?m)^([ \t]*)(ctx->downcount = _dc;\n)([ \t]*)(ppc_fallback_instruction\([^\n]+;\n)([ \t]*)(_dc = ctx->downcount;)',
        r'\1ctx->cr = _cr;\n\1\2\3\4\5\6\n\5_cr = ctx->cr;', src)
    src = re.sub(
        r'(?m)^([ \t]*)(ppc_fallback_instruction\([^\n]+;)$',
        r'\1ctx->cr = _cr;\n\1\2\n\1_cr = ctx->cr;', src)
    # implicit function end
    src = re.sub(r'(?m)^(    ctx->downcount = _dc;)\n\}$',
                 r'    ctx->cr = _cr;\n\1\n}', src)
    # Collapse duplicate synchronizations inserted around fallback/exits.
    src = re.sub(r'(ctx->cr = _cr;)((?:[ \t]*\n[ \t]*(?:ctx->downcount = _dc;|_dc = ctx->downcount;|ppc_fallback_instruction\([^\n]+\);))*[ \t]*\n[ \t]*)ctx->cr = _cr;',
                 r'\1\2', src)
    src = re.sub(r'(_cr = ctx->cr;)((?:[ \t]*\n[ \t]*(?:ctx->downcount = _dc;|_dc = ctx->downcount;|ppc_fallback_instruction\([^\n]+\);))*[ \t]*\n[ \t]*)_cr = ctx->cr;',
                 r'\1\2', src)
    return src


def _rewrite_switches(root: str):
    chunks = os.path.join(root, 'chunks')
    if not os.path.isdir(chunks):
        return
    for name in sorted(os.listdir(chunks)):
        if not name.endswith('.c'):
            continue
        path = os.path.join(chunks, name)
        src = open(path, 'r', encoding='utf-8', errors='surrogateescape').read()
        if CHUNK_MARKER not in src or 'switch (((ctx->pc - 0x' in src:
            continue
        m = re.search(r'(?m)^void func_([0-9A-F]{8})\(CPUState\* ctx\) \{', src)
        if not m:
            continue
        base = int(m.group(1), 16)
        # Only rewrite when every case lies inside the 16 KiB chunk span.
        cases = re.findall(r'(?m)^\s*case 0x([0-9A-F]{8})u: goto label_([0-9A-F]{8});$', src)
        if not cases:
            continue
        addrs = [int(a, 16) for a, _ in cases]
        if min(addrs) < base or max(addrs) >= base + 0x4000:
            continue

        def crepl(mm):
            addr = int(mm.group(2), 16)
            off = (addr - base) >> 2
            return f'{mm.group(1)}case 0x{off:X}u: goto label_{mm.group(3)};'

        new = src.replace(
            'switch (ctx->pc) {',
            f'switch (((ctx->pc - 0x{base:08X}u) >> 2) | ((ctx->pc & 3u) << 29)) {{')
        new = re.sub(
            r'(?m)^(\s*)case 0x([0-9A-F]{8})u: goto label_([0-9A-F]{8});$',
            crepl, new)
        if new != src:
            open(path, 'w', encoding='utf-8', errors='surrogateescape').write(new)


def transform_header(src: str) -> str:
    if HEADER_MARKER in src:
        return src
    start_markers = [
        "static inline f64 dolrecomp_f32_from_bits(u32 bits) {",
        "static inline f32 dolrecomp_f32_from_bits(u32 bits) {",
    ]
    end_marker = "static inline f64 dolrecomp_f64_from_bits(u64 bits) {"
    m = re.search(r"(?m)^// colors-opt: generated float conversion fast path v\d+\n", src)
    start = m.start() if m else -1
    if start < 0:
        for marker in start_markers:
            start = src.find(marker)
            if start >= 0:
                break
    end = src.find(end_marker)
    if start < 0 or end < 0 or end <= start:
        raise RuntimeError("unrecognized generated.h layout")
    # The replacement spans from the helper block through the float conversion
    # helpers, just before the function-entry prototype list?  Actually the
    # existing layout has prototypes after helpers; locate that boundary.
    # find the line preceding helper block if marker was present
    hid = '__attribute__((visibility("hidden"))) '
    proto_lines = [hid + "u64 colors_batch_current_timebase(CPUState* ctx);",
                   hid + "extern int colors_hle_direct_enabled;",
                   hid + "extern int g_batch_slow;",
                   hid + "int colors_render_hle_try_call(CPUState* ctx, u32 address);",
                   hid + "void colors_render_hle_guest_begin(CPUState* ctx, u32 address);",
                   hid + "void colors_render_hle_guest_end(CPUState* ctx, u32 address, bool completed);",
                   hid + "void colors_render_hle_poll(CPUState* ctx);",
                   hid + "void colors_render_hle_sync(CPUState* ctx);",
                   hid + "void colors_render_hle_note_write(CPUState* ctx, u32 addr, u32 len);",
                   hid + "void colors_render_hle_note_ptr(CPUState* ctx, const u8* p, u32 len);",
                   hid + "void colors_render_hle_batch_end(CPUState* ctx);"]
    for fn in sorted(set(HLE_FUNCTIONS.values())):
        proto_lines.append(
            f'__attribute__((visibility("hidden"))) bool {fn}(CPUState* ctx);')
    protos = "\n".join(proto_lines)
    helpers = """static __attribute__((noinline)) f64 dolrecomp_f32_from_bits_slow(u32 bits) {
    return f64_value(convert_to_double(bits));
}

static inline __attribute__((always_inline)) f64 dolrecomp_f32_from_bits(u32 bits) {
    const u32 a = bits & 0x7FFFFFFFu;
    if (__builtin_expect(a - 0x7F800001u > 0x003FFFFEu, 1))
        return (f64)f32_value(bits);
    return dolrecomp_f32_from_bits_slow(bits);
}

static __attribute__((noinline)) u32 dolrecomp_f32_to_bits_slow(f64 value) {
    return convert_to_single(f64_bits(value));
}

static inline __attribute__((always_inline)) u32 dolrecomp_f32_to_bits(f64 value) {
    const u64 bits = f64_bits(value);
    const u32 exp = (u32)((bits >> 52) & 0x7FFu);
    if (__builtin_expect(exp > 896u, 1))
        return (u32)(((bits >> 32) & 0xC0000000u) | ((bits >> 29) & 0x3FFFFFFFu));
    if ((bits << 1) == 0u)
        return (u32)((bits >> 32) & 0xC0000000u);
    return dolrecomp_f32_to_bits_slow(value);
}

static inline __attribute__((always_inline)) void dolrecomp_fcmp_inline_cr(
    CPUState* ctx, u32* crp, u8 crfd, f64 a, f64 b, bool ordered) {
    if (__builtin_expect(a == a && b == b, 1)) {
        const u32 compare = a < b ? 0x8u : (a > b ? 0x4u : 0x2u);
        ctx->fpscr |= compare << 12;
        const u32 shift = 4u * (7u - crfd);
        *crp = (*crp & ~(0xFu << shift)) | (compare << shift);
        return;
    }
    ctx->cr = *crp;
    ppc_fcmp(ctx, crfd, a, b, ordered);
    *crp = ctx->cr;
}

static __attribute__((noinline)) u8* dolrecomp_sp_window(
    CPUState* ctx, u32 sp, s32 minoff, u32 span) {
    const u32 start = sp + (u32)minoff;
    const u32 off = start & 0x3FFFFFFFu;
    if (__builtin_expect((start & 0x80000000u) != 0u && off + span <= ctx->ram_size, 1))
        return ctx->ram + off;
    if (ctx->exram && off >= 0x10000000u &&
        off - 0x10000000u + span <= ctx->exram_size) {
        if (__builtin_expect(ctx->exram == ctx->ram + 0x10000000u, 1))
            return ctx->ram + off;
        return ctx->exram + (off - 0x10000000u);
    }
    return NULL;
}

static __attribute__((noinline, cold)) u8 dolrecomp_sp_read8_slow(CPUState* ctx, u32 ea) { return mem_read8(ctx, ea); }
static __attribute__((noinline, cold)) u16 dolrecomp_sp_read16_slow(CPUState* ctx, u32 ea) { return mem_read16(ctx, ea); }
static __attribute__((noinline, cold)) u32 dolrecomp_sp_read32_slow(CPUState* ctx, u32 ea) { return mem_read32(ctx, ea); }
static __attribute__((noinline, cold)) u64 dolrecomp_sp_read64_slow(CPUState* ctx, u32 ea) { return mem_read64(ctx, ea); }
static __attribute__((noinline, cold)) void dolrecomp_sp_write8_slow(CPUState* ctx, u32 ea, u8 v) { mem_write8(ctx, ea, v); }
static __attribute__((noinline, cold)) void dolrecomp_sp_write16_slow(CPUState* ctx, u32 ea, u16 v) { mem_write16(ctx, ea, v); }
static __attribute__((noinline, cold)) void dolrecomp_sp_write32_slow(CPUState* ctx, u32 ea, u32 v) { mem_write32(ctx, ea, v); }
static __attribute__((noinline, cold)) void dolrecomp_sp_write64_slow(CPUState* ctx, u32 ea, u64 v) { mem_write64(ctx, ea, v); }

static __attribute__((always_inline)) inline u8 dolrecomp_sp_read8(CPUState* ctx, u8* p, u32 ea) {
    if (__builtin_expect(p != NULL, 1)) return ((const GuestMemAccess*)p)->b;
    return dolrecomp_sp_read8_slow(ctx, ea);
}
static __attribute__((always_inline)) inline u16 dolrecomp_sp_read16(CPUState* ctx, u8* p, u32 ea) {
    if (__builtin_expect(p != NULL, 1)) return read_be16(p);
    return dolrecomp_sp_read16_slow(ctx, ea);
}
static __attribute__((always_inline)) inline u32 dolrecomp_sp_read32(CPUState* ctx, u8* p, u32 ea) {
    if (__builtin_expect(p != NULL, 1)) return read_be32(p);
    return dolrecomp_sp_read32_slow(ctx, ea);
}
static __attribute__((always_inline)) inline u64 dolrecomp_sp_read64(CPUState* ctx, u8* p, u32 ea) {
    if (__builtin_expect(p != NULL, 1)) return read_be64(p);
    return dolrecomp_sp_read64_slow(ctx, ea);
}
static __attribute__((always_inline)) inline void dolrecomp_sp_write8(CPUState* ctx, u8* p, u32 ea, u8 v) {
    if (__builtin_expect(p != NULL && !g_mem_write_journal, 1)) { ((GuestMemAccess*)p)->b = v; return; }
    dolrecomp_sp_write8_slow(ctx, ea, v);
}
static __attribute__((always_inline)) inline void dolrecomp_sp_write16(CPUState* ctx, u8* p, u32 ea, u16 v) {
    if (__builtin_expect(p != NULL && !g_mem_write_journal, 1)) { write_be16(p, v); return; }
    dolrecomp_sp_write16_slow(ctx, ea, v);
}
static __attribute__((always_inline)) inline void dolrecomp_sp_write32(CPUState* ctx, u8* p, u32 ea, u32 v) {
    if (__builtin_expect(p != NULL && !g_mem_write_journal, 1)) { write_be32(p, v); return; }
    dolrecomp_sp_write32_slow(ctx, ea, v);
}
static __attribute__((always_inline)) inline void dolrecomp_sp_write64(CPUState* ctx, u8* p, u32 ea, u64 v) {
    if (__builtin_expect(p != NULL && !g_mem_write_journal, 1)) { write_be64(p, v); return; }
    dolrecomp_sp_write64_slow(ctx, ea, v);
}

static __attribute__((noinline, cold)) bool dolrecomp_sp_psq_load_slow(CPUState* ctx, u8 fr, u32 ea, bool w, u8 gqr, bool indexed, u32 cia) {
    return ppc_psq_load(ctx, fr, ea, w, gqr, indexed, cia);
}
static __attribute__((noinline, cold)) bool dolrecomp_sp_psq_store_slow(CPUState* ctx, u8 fr, u32 ea, bool w, u8 gqr, bool indexed, u32 cia) {
    return ppc_psq_store(ctx, fr, ea, w, gqr, indexed, cia);
}
static __attribute__((always_inline)) inline bool dolrecomp_sp_psq_load(CPUState* ctx, u8* p, u8 fr, u32 ea, bool w, u8 gqr_index, bool indexed, u32 cia) {
    if (__builtin_expect(p != NULL && !indexed && (ctx->hid2 & PPC_HID2_LSQE) != 0u, 1)) {
        const u32 gqr = ctx->gqr[gqr_index & 7u];
        if (__builtin_expect((u8)((gqr >> 16) & 7u) == 0u, 1)) {
            ctx->fpr[fr] = ppc_psq_load_f32_hdr(read_be32(p));
            ctx->ps1[fr] = w ? 1.0 : ppc_psq_load_f32_hdr(read_be32(p + 4u));
            return true;
        }
    }
    return dolrecomp_sp_psq_load_slow(ctx, fr, ea, w, gqr_index, indexed, cia);
}
static __attribute__((always_inline)) inline bool dolrecomp_sp_psq_store(CPUState* ctx, u8* p, u8 fr, u32 ea, bool w, u8 gqr_index, bool indexed, u32 cia) {
    if (__builtin_expect(p != NULL, 1) && __builtin_expect(!g_mem_write_journal, 1) && !indexed && (ctx->hid2 & PPC_HID2_LSQE) != 0u) {
        const u32 gqr = ctx->gqr[gqr_index & 7u];
        if (__builtin_expect((gqr & 7u) == 0u, 1)) {
            const u32 lo = convert_to_single_ftz(f64_bits(ctx->fpr[fr]));
            if (w) write_be32(p, lo);
            else {
                const u32 hi = convert_to_single_ftz(f64_bits(ctx->ps1[fr]));
                write_be64(p, ((u64)lo << 32) | (u64)hi);
            }
            return true;
        }
    }
    return dolrecomp_sp_psq_store_slow(ctx, fr, ea, w, gqr_index, indexed, cia);
}

static __attribute__((always_inline)) inline u32 dolrecomp_f32_bits(f32 v) {
    u32 b; memcpy(&b, &v, 4); return b;
}
static __attribute__((always_inline)) inline void dolrecomp_fprf_f32_bits(CPUState* ctx, u32 bits) {
    const u32 exponent = (bits >> 23) & 0xFFu;
    u32 cls;
    if (__builtin_expect(exponent != 0u, 1)) {
        cls = 0x04u | ((bits >> 29) & 4u);
    } else {
        const u32 sign = bits >> 31;
        const u32 fraction = bits & 0x007FFFFFu;
        cls = fraction ? (sign ? 0x18u : 0x14u) : (sign ? 0x12u : 0x02u);
    }
    ctx->fpscr = (ctx->fpscr & ~(0x1Fu << 12)) | (cls << 12);
}
static __attribute__((always_inline)) inline void dolrecomp_fprf_f32(CPUState* ctx, f32 value) {
    dolrecomp_fprf_f32_bits(ctx, dolrecomp_f32_bits(value));
}
static __attribute__((always_inline)) inline bool dolrecomp_fast_f32_bits(CPUState* ctx, f64 value, u32* out) {
    if (__builtin_expect((ctx->fpscr & 4u) == 0u, 1)) {
        const f32 rounded = (f32)value;
        const u32 rb = dolrecomp_f32_bits(rounded);
        if (__builtin_expect((rb & 0x7F800000u) != 0x7F800000u, 1)) {
            *out = rb;
            return true;
        }
        return false;
    }
    const u64 bits = f64_bits(value);
    const u64 absbits = bits & 0x7FFFFFFFFFFFFFFFull;
    if (absbits >= 0x7FF0000000000000ull)
        return false;
    if (absbits < 0x3810000000000000ull) {
        *out = (u32)(bits >> 32) & 0x80000000u;
        return true;
    }
    const f32 rounded = (f32)value;
    const u32 rb = dolrecomp_f32_bits(rounded);
    if ((rb & 0x7F800000u) == 0x7F800000u)
        return false;
    *out = rb;
    return true;
}
static __attribute__((always_inline)) inline bool dolrecomp_fast_f32(CPUState* ctx, f64 value, f32* out) {
    if (__builtin_expect((ctx->fpscr & 4u) == 0u, 1)) {
        const f32 rounded = (f32)value;
        if (__builtin_expect((dolrecomp_f32_bits(rounded) & 0x7F800000u) != 0x7F800000u, 1)) {
            *out = rounded;
            return true;
        }
        return false;
    }
    const u64 bits = f64_bits(value);
    const u64 absbits = bits & 0x7FFFFFFFFFFFFFFFull;
    if (absbits >= 0x7FF0000000000000ull)
        return false;
    if (absbits < 0x3810000000000000ull) {
        *out = f32_value((u32)(bits >> 32) & 0x80000000u);
        return true;
    }
    const f32 rounded = (f32)value;
    if ((dolrecomp_f32_bits(rounded) & 0x7F800000u) == 0x7F800000u)
        return false;
    *out = rounded;
    return true;
}
static __attribute__((always_inline)) inline bool dolrecomp_force25_fast(f64 value, f64* out) {
    u64 bits = f64_bits(value);
    if (__builtin_expect((bits & 0x7FFFFFFull) == 0, 1)) {
        *out = value;
        return true;
    }
    const u64 exponent = bits & 0x7FF0000000000000ull;
    const u64 fraction = bits & 0x000FFFFFFFFFFFFFull;
    if (exponent == 0 && fraction != 0)
        return false;
    bits = (bits & 0xFFFFFFFFF8000000ull) + (bits & 0x8000000ull);
    *out = f64_value(bits);
    return true;
}
static __attribute__((always_inline)) inline void dolrecomp_fmuls_fast(CPUState* ctx, u8 d, u8 a, u8 c) {
    f64 cv;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->fpr[c], &cv), 1)) {
        u32 rb;
        if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] * cv, &rb), 1)) {
            const f64 v = (f64)f32_value(rb);
            ctx->fpr[d] = v;
            ctx->ps1[d] = v;
            dolrecomp_fprf_f32_bits(ctx, rb);
            ctx->fpscr &= ~(0x00060000u);
            return;
        }
    }
    ppc_fmuls(ctx, d, a, c);
}
static __attribute__((always_inline)) inline void dolrecomp_fadds_fast(CPUState* ctx, u8 d, u8 a, u8 b) {
    u32 rb;
    if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] + ctx->fpr[b], &rb), 1)) {
        const f64 v = (f64)f32_value(rb);
        ctx->fpr[d] = v; ctx->ps1[d] = v; dolrecomp_fprf_f32_bits(ctx, rb); return;
    }
    ppc_fadds(ctx, d, a, b);
}
static __attribute__((always_inline)) inline void dolrecomp_fsubs_fast(CPUState* ctx, u8 d, u8 a, u8 b) {
    u32 rb;
    if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] - ctx->fpr[b], &rb), 1)) {
        const f64 v = (f64)f32_value(rb);
        ctx->fpr[d] = v; ctx->ps1[d] = v; dolrecomp_fprf_f32_bits(ctx, rb); return;
    }
    ppc_fsubs(ctx, d, a, b);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_add_fast(CPUState* ctx, u8 d, u8 a, u8 b) {
    u32 rb0, rb1;
    if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] + ctx->fpr[b], &rb0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->ps1[a] + ctx->ps1[b], &rb1), 1)) {
        ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
    }
    ppc_ps_add_op(ctx, d, a, b);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_sub_fast(CPUState* ctx, u8 d, u8 a, u8 b) {
    u32 rb0, rb1;
    if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] - ctx->fpr[b], &rb0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->ps1[a] - ctx->ps1[b], &rb1), 1)) {
        ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
    }
    ppc_ps_sub_op(ctx, d, a, b);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_mul_fast(CPUState* ctx, u8 d, u8 a, u8 c) {
    f64 c0, c1; u32 rb0, rb1;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->fpr[c], &c0) &&
                         dolrecomp_force25_fast(ctx->ps1[c], &c1) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] * c0, &rb0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->ps1[a] * c1, &rb1), 1)) {
        ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
    }
    ppc_ps_mul_op(ctx, d, a, c);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_muls0_fast(CPUState* ctx, u8 d, u8 a, u8 c) {
    f64 c0; u32 rb0, rb1;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->fpr[c], &c0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] * c0, &rb0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->ps1[a] * c0, &rb1), 1)) {
        ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
    }
    ppc_ps_muls0(ctx, d, a, c);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_madd_fast(CPUState* ctx, u8 d, u8 a, u8 c, u8 b, bool subtract, bool negative) {
    f64 c0, c1;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->fpr[c], &c0) &&
                         dolrecomp_force25_fast(ctx->ps1[c], &c1), 1)) {
        const f64 b0 = subtract ? -ctx->fpr[b] : ctx->fpr[b];
        const f64 b1 = subtract ? -ctx->ps1[b] : ctx->ps1[b];
        const f64 q0 = fma(ctx->fpr[a], c0, b0);
        const f64 q1 = fma(ctx->ps1[a], c1, b1);
        if (__builtin_expect((f64_bits(q0) & 0x1FFFFFFFull) != 0x10000000ull &&
                             (f64_bits(q1) & 0x1FFFFFFFull) != 0x10000000ull, 1)) {
            u32 rb0, rb1;
            if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, q0, &rb0) &&
                                 dolrecomp_fast_f32_bits(ctx, q1, &rb1), 1)) {
                if (negative) { rb0 ^= 0x80000000u; rb1 ^= 0x80000000u; }
                ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
            }
        }
    }
    ppc_ps_madd_op(ctx, d, a, c, b, subtract, negative);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_madds0_fast(CPUState* ctx, u8 d, u8 a, u8 c, u8 b) {
    f64 c0;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->fpr[c], &c0), 1)) {
        const f64 q0 = fma(ctx->fpr[a], c0, ctx->fpr[b]);
        const f64 q1 = fma(ctx->ps1[a], c0, ctx->ps1[b]);
        if (__builtin_expect((f64_bits(q0) & 0x1FFFFFFFull) != 0x10000000ull &&
                             (f64_bits(q1) & 0x1FFFFFFFull) != 0x10000000ull, 1)) {
            u32 rb0, rb1;
            if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, q0, &rb0) &&
                                 dolrecomp_fast_f32_bits(ctx, q1, &rb1), 1)) {
                ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
            }
        }
    }
    ppc_ps_madds0(ctx, d, a, c, b);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_madds1_fast(CPUState* ctx, u8 d, u8 a, u8 c, u8 b) {
    f64 c0;
    if (__builtin_expect(dolrecomp_force25_fast(ctx->ps1[c], &c0), 1)) {
        const f64 q0 = fma(ctx->fpr[a], c0, ctx->fpr[b]);
        const f64 q1 = fma(ctx->ps1[a], c0, ctx->ps1[b]);
        if (__builtin_expect((f64_bits(q0) & 0x1FFFFFFFull) != 0x10000000ull &&
                             (f64_bits(q1) & 0x1FFFFFFFull) != 0x10000000ull, 1)) {
            u32 rb0, rb1;
            if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, q0, &rb0) &&
                                 dolrecomp_fast_f32_bits(ctx, q1, &rb1), 1)) {
                ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
            }
        }
    }
    ppc_ps_madds1(ctx, d, a, c, b);
}
static __attribute__((always_inline)) inline void dolrecomp_ps_sum0_fast(CPUState* ctx, u8 d, u8 a, u8 c, u8 b) {
    u32 rb0, rb1;
    if (__builtin_expect(dolrecomp_fast_f32_bits(ctx, ctx->fpr[a] + ctx->ps1[b], &rb0) &&
                         dolrecomp_fast_f32_bits(ctx, ctx->ps1[c], &rb1), 1)) {
        ctx->fpr[d] = (f64)f32_value(rb0); ctx->ps1[d] = (f64)f32_value(rb1); dolrecomp_fprf_f32_bits(ctx, rb0); return;
    }
    ppc_ps_sum0(ctx, d, a, c, b);
}

static inline f64 dolrecomp_f64_from_bits(u64 bits) {
    f64 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline u64 dolrecomp_f64_to_bits(f64 value) {
    u64 bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static inline f64 dolrecomp_ps_from_bits(u32 bits) {
    return dolrecomp_f32_from_bits(bits);
}

static inline u32 dolrecomp_ps_to_bits(f64 value) {
    return dolrecomp_f32_to_bits(value);
}
"""
    replacement = f"""{HEADER_MARKER}
{protos}

{helpers}
"""
    # find boundary where existing helper block ends: the block from start
    # through the end of dolrecomp_ps_to_bits, immediately before
    # "// Function entry points" if present, else before the prototype list.
    proc_start = src.find("static inline f64 dolrecomp_f32_from_bits", start)
    if proc_start < 0:
        proc_start = start
    old_end_marker = "// Function entry points"
    old_end = src.find(old_end_marker, proc_start)
    if old_end < 0:
        # fallback: existing transform_header replacement ends at end marker
        old_end = end
    out = src[:start] + replacement + src[old_end:]
    out = out.replace(
        "extern unsigned dolrecomp_call_depth;",
        '__attribute__((visibility("hidden"))) extern unsigned dolrecomp_call_depth;')
    return out


def _transform_chunk_file(path: str) -> int:
    src = open(path, "r", encoding="utf-8", errors="surrogateescape").read()
    new = transform_chunk(src)
    if new != src:
        open(path, "w", encoding="utf-8", errors="surrogateescape").write(new)
        return 1
    return 0



def _apply_r1_cache(src: str) -> str:
    src = src.replace('ctx->gpr[1]', '_r1')
    src = src.replace(
        's64 _dc = ctx->downcount;',
        's64 _dc = ctx->downcount;\n    u32 _r1 = ctx->gpr[1];')
    src = re.sub(
        r'(ppc_fallback_instruction\(ctx, [^\n]+;)\n',
        r'\1\n    _r1 = ctx->gpr[1];\n', src)
    src = re.sub(
        r'(?m)^([ \t]*)(loop_[0-9A-Fa-f]+\(ctx\);)$',
        r'\1\2\n\1_r1 = ctx->gpr[1];', src)
    src = re.sub(
        r'(?m)^([ \t]*)(func_[0-9A-F]{8}\(ctx\);)$',
        r'\1\2\n\1_r1 = ctx->gpr[1];', src)
    src = re.sub(
        r'(?m)^([ \t]*)(const bool _hok = colors_hle_[^\n]+;)$',
        r'\1\2\n\1_r1 = ctx->gpr[1];', src)
    src = re.sub(
        r'(?m)^(\s*)ctx->downcount = _dc;$',
        r'\1ctx->gpr[1] = _r1;\n\1ctx->downcount = _dc;', src)
    src = src.replace(
        '{ ctx->cr = _cr; ctx->downcount = _dc; return; }',
        '{ ctx->cr = _cr; ctx->gpr[1] = _r1; ctx->downcount = _dc; return; }')
    src = src.replace(
        '{ ctx->downcount = _dc; return; }',
        '{ ctx->gpr[1] = _r1; ctx->downcount = _dc; return; }')
    return src


def _post_transform_file(path: str) -> None:
    src = open(path, "r", encoding="utf-8", errors="surrogateescape").read()
    if POST_MARKER in src or "s64 _dc = ctx->downcount;" not in src:
        return
    new = _apply_sp_window(src)
    new = _apply_fast_fp(new)
    new = _hoist_fp_availability(new)
    new = _apply_cr_cache(new)
    new = _apply_r1_cache(new)
    idx = new.find("\n")
    if idx >= 0:
        new = new[:idx + 1] + POST_MARKER + "\n" + new[idx + 1:]
    open(path, "w", encoding="utf-8", errors="surrogateescape").write(new)


def optimize_tree(root: str, quiet: bool = False) -> int:
    header = os.path.join(root, "generated.h")
    if os.path.isfile(header):
        src = open(header, "r", encoding="utf-8", errors="surrogateescape").read()
        new = transform_header(src)
        if new != src:
            open(header, "w", encoding="utf-8", errors="surrogateescape").write(new)
    changed = 0
    chunks = os.path.join(root, "chunks")
    if os.path.isdir(chunks):
        chunk_paths = [os.path.join(chunks, name) for name in sorted(os.listdir(chunks))
                       if name.endswith(".c")]
        workers = min(12, os.cpu_count() or 1)
        if workers > 1 and len(chunk_paths) > 4:
            import concurrent.futures, multiprocessing
            with concurrent.futures.ProcessPoolExecutor(
                    max_workers=workers,
                    mp_context=multiprocessing.get_context("fork")) as ex:
                changed = sum(ex.map(_transform_chunk_file, chunk_paths, chunksize=4))
        else:
            changed = sum(_transform_chunk_file(p) for p in chunk_paths)
        _trim_switches(root)
        if workers > 1 and len(chunk_paths) > 4:
            import concurrent.futures, multiprocessing
            with concurrent.futures.ProcessPoolExecutor(
                    max_workers=workers,
                    mp_context=multiprocessing.get_context("fork")) as ex:
                list(ex.map(_post_transform_file, chunk_paths, chunksize=4))
        else:
            for p in chunk_paths:
                _post_transform_file(p)
    if not quiet:
        print(f"optimize_generated: transformed {changed} chunk files")
    return changed


def stage_and_optimize(source: str, dest: str) -> int:
    """Stage generated.h + chunks into dest and apply the optimizer once.

    Re-running configure skips the copy when the generated inputs and this
    script are unchanged, so build timestamps stay stable.
    """
    stamp_path = os.path.join(dest, ".colors-opt-stamp")
    newest = 0.0
    files = [os.path.join(source, "generated.h")]
    chunk_src = os.path.join(source, "chunks")
    if os.path.isdir(chunk_src):
        for name in os.listdir(chunk_src):
            if name.endswith(".c"):
                files.append(os.path.join(chunk_src, name))
    for path in files:
        try:
            newest = max(newest, os.stat(path).st_mtime_ns)
        except OSError:
            pass
    script_hash = hashlib.sha256(open(__file__, "rb").read()).hexdigest()
    stamp = f"{newest}:{script_hash}"
    try:
        if open(stamp_path, "r").read() == stamp:
            if os.path.isfile(os.path.join(dest, "generated.h")) and os.path.isdir(
                os.path.join(dest, "chunks")
            ):
                return 0
    except OSError:
        pass

    os.makedirs(dest, exist_ok=True)
    dest_header = os.path.join(dest, "generated.h")
    if os.path.lexists(dest_header):
        os.unlink(dest_header) if os.path.islink(dest_header) or os.path.isfile(dest_header) else shutil.rmtree(dest_header)
    shutil.copyfile(os.path.join(source, "generated.h"), dest_header)
    dest_chunks = os.path.join(dest, "chunks")
    if os.path.islink(dest_chunks) or os.path.isfile(dest_chunks):
        os.unlink(dest_chunks)
    elif os.path.isdir(dest_chunks):
        shutil.rmtree(dest_chunks)
    os.makedirs(dest_chunks)
    if os.path.isdir(chunk_src):
        for name in os.listdir(chunk_src):
            if name.endswith(".c"):
                shutil.copyfile(os.path.join(chunk_src, name), os.path.join(dest_chunks, name))
    optimize_tree(dest)
    with open(stamp_path, "w") as f:
        f.write(stamp)
    print(f"optimize_generated: staged optimized generated output into {dest}")
    return 0


def main(argv):
    if len(argv) == 2:
        optimize_tree(argv[1])
        return 0
    if len(argv) == 3:
        return stage_and_optimize(argv[1], argv[2])
    print(
        f"usage: {argv[0]} <generated-dir> | {argv[0]} <source-generated-dir> <staged-dir>",
        file=sys.stderr,
    )
    return 2


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
