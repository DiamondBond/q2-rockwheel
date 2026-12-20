#!/usr/bin/env python3
"""Check that ROLO's code after its copy stays in IRAM, on a rockbox.elf for
the PortalPlayer iPods or the classic:

    python3 -I tools/check_rolo_iram.py [--objdump PATH] [-v] rockbox.elf

rolo_restart() copies the new firmware over the old one in SDRAM and then
runs on to its jump into it; on a PortalPlayer, rolo_restart_cop() keeps
the COP waiting for that jump from its answer (cpu_reply = 1) on, which
lets the CPU's copy begin. Code they reach in SDRAM by then is the new
firmware's, run with interrupts off. From the copy loop in rolo_restart()
and from that answer, this follows every branch and call, through veneers
and any pc loaded from a literal, and fails if one leads outside the ELF's
IRAM code (.iram), if a load or store at an address it can work out goes
outside IRAM and the I/O registers, if a branch goes where it can't work
out, or if either returns. The jumps into the new firmware, a bx to a
register in rolo_restart() and rolo_restart_cop(), are listed.

Exit status: 0 passed, 1 failed, 2 could not check.
"""
import argparse
import re
import shutil
import struct
import subprocess
import sys

CONDS = {'eq', 'ne', 'cs', 'hs', 'cc', 'lo', 'mi', 'pl', 'vs', 'vc', 'hi',
         'ls', 'ge', 'lt', 'gt', 'le', 'al'}
REGS = {'r%d' % i: i for i in range(16)}
REGS.update({'sb': 9, 'sl': 10, 'fp': 11, 'ip': 12, 'sp': 13, 'lr': 14,
             'pc': 15})
SP, LR, PC = 13, 14, 15
# Register values: None unknown, an int a constant, or one of these
ENTRY_LR = 'entry lr'   # a called function's return address
CALLER_LR = 'caller lr' # rolo_restart()'s caller's, in SDRAM

# I/O ranges by the IRAM's 1 MB: PortalPlayer (pp5020.h: the devices, the
# cache's status and MMAP registers), S5L8702 (s5l8702.h)
TARGETS = {
    0x400: ('PortalPlayer', [(0x60000000, 0x80000000),
                             (0xf0000000, 0x100000000)]),
    0x000: ('S5L8702', [(0x38000000, 0x40000000)]),
}


class Elf:
    def __init__(self, path):
        self.data = open(path, 'rb').read()
        d = self.data
        if d[:4] != b'\x7fELF' or d[4] != 1 or d[5] != 1:
            raise SystemExit('%s: not a 32-bit little-endian ELF' % path)
        (shoff,) = struct.unpack_from('<I', d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from('<HHH', d, 0x2e)
        raw = [struct.unpack_from('<10I', d, shoff + i * shentsize)
               for i in range(shnum)]
        names = raw[shstrndx]
        self.sections = []
        for s in raw:
            name = d[names[4] + s[0]:d.index(b'\0', names[4] + s[0])]
            self.sections.append({'name': name.decode(), 'type': s[1],
                                  'flags': s[2], 'addr': s[3],
                                  'offset': s[4], 'size': s[5],
                                  'link': s[6]})
        self.symbols = []
        for s in self.sections:
            if s['type'] != 2:  # SHT_SYMTAB
                continue
            strtab = self.sections[s['link']]['offset']
            for off in range(s['offset'], s['offset'] + s['size'], 16):
                name_off, value, size, info, _, shndx = \
                    struct.unpack_from('<IIIBBH', d, off)
                if shndx == 0 or shndx >= 0xff00:
                    continue
                name = d[strtab + name_off:d.index(b'\0', strtab + name_off)]
                name = name.decode()
                if not name or name.startswith('$') or name.startswith('.L'):
                    continue
                if info & 0xf not in (0, 1, 2):  # NOTYPE, OBJECT, FUNC
                    continue
                self.symbols.append((value, size, name))
        self.symbols.sort()

    def section(self, name):
        for s in self.sections:
            if s['name'] == name:
                return s
        return None

    def word(self, addr):
        """the 32-bit word at addr in a section with contents, or None"""
        for s in self.sections:
            if (s['type'] == 1 and s['flags'] & 2  # PROGBITS, ALLOC
                    and s['addr'] <= addr and addr + 4 <= s['addr'] + s['size']):
                return struct.unpack_from(
                    '<I', self.data, s['offset'] + addr - s['addr'])[0]
        return None

    def symbol(self, name):
        """its address and size, the size up to the next symbol if none"""
        for value, size, n in self.symbols:
            if n == name:
                if not size:
                    after = [v for v, _, _ in self.symbols if v > value]
                    size = min(after) - value if after else 0
                return value, size
        return None

    def name(self, addr):
        best = None
        for value, size, n in self.symbols:
            if value > addr:
                break
            if best is None or value >= best[0]:
                best = (value, n)
        if best is None or addr - best[0] >= 0x10000:
            return '%#x' % addr
        off = addr - best[0]
        return '%#x <%s%s>' % (addr, best[1], '+%#x' % off if off else '')


def disassemble(objdump, path, section):
    out = subprocess.run([objdump, '-d', '-j', section['name'], path],
                         check=True, capture_output=True, text=True).stdout
    code = {}
    line_re = re.compile(r'^\s*([0-9a-f]+):\s+([0-9a-f]+)\s+(\S+)\s*(.*)$')
    for line in out.splitlines():
        m = line_re.match(line)
        if not m:
            continue
        addr, raw, mnem, ops = m.groups()
        ops = ops.split(';')[0].strip()
        code[int(addr, 16)] = (len(raw), int(raw, 16), mnem, ops)
    return code


def reg(text):
    return REGS.get(text.strip().rstrip('!').lower())


def imm(text):
    """an immediate operand, signed as written"""
    t = text.strip()
    if not t.startswith('#'):
        return None
    return int(t[1:], 0)


def literal(elf, a, text):
    """the word a pc-relative load at a reads, if text is [pc, #off]"""
    m = re.match(r'\[\s*pc\s*(?:,\s*(#[-\w]+))?\s*\]$', text)
    if not m:
        return None, False
    return elf.word(a + 8 + (imm(m.group(1)) if m.group(1) else 0)), True


def reglist(text):
    m = re.search(r'\{([^}]*)\}', text)
    regs = set()
    if not m:
        return regs
    for part in m.group(1).split(','):
        part = part.strip()
        if '-' in part:
            a, b = part.split('-')
            regs.update(range(reg(a), reg(b) + 1))
        elif reg(part) is not None:
            regs.add(reg(part))
    return regs


def split_branch(mnem):
    for base in ('blx', 'bl', 'bx', 'b'):
        if mnem.startswith(base) and mnem[len(base):] in CONDS | {''}:
            return base
    return None


def operands(ops):
    """top-level operands, the bracketed address and register list kept"""
    out, depth, cur = [], 0, ''
    for c in ops:
        if c in '[{':
            depth += 1
        elif c in ']}':
            depth -= 1
        if c == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += c
    if cur.strip():
        out.append(cur.strip())
    return out


class Checker:
    def __init__(self, elf, code, iram, data_ranges, io_ranges):
        self.elf, self.code = elf, code
        self.iram = iram
        self.data_ranges = data_ranges
        self.io_ranges = io_ranges
        self.failures = []
        self.exits = []
        self.unresolved = []
        self.reached = {}
        self.summaries = {}

    def in_iram_code(self, addr):
        return self.iram[0] <= addr < self.iram[1]

    def data_ok(self, addr):
        return any(a <= addr < b for a, b in self.data_ranges + self.io_ranges)

    def fail(self, chain, text):
        self.failures.append(' -> '.join(chain + [text]))

    def access(self, chain, a, st, mnem, ops):
        """a load's or store's address checked; the base's writeback"""
        parts = operands(ops)
        post = None
        if mnem.startswith(('ldr', 'str')):
            m = None
            for i, p in enumerate(parts):
                m = re.match(r'\[\s*(\w+)\s*(?:,\s*([^\]]+))?\](!?)$', p)
                if m:
                    post = parts[i + 1] if i + 1 < len(parts) else None
                    break
            if not m:
                return
            base, off, wb = reg(m.group(1)), m.group(2), m.group(3)
            disp = imm(off) if off else 0
            if base == PC:
                lit = a + 8 + (disp if disp is not None else 0)
                if disp is None or not self.in_iram_code(lit):
                    self.fail(chain, '%s: literal outside IRAM' %
                              self.elf.name(a))
                return
            v = st[base]
            if isinstance(v, int):
                where = (v + (disp if (disp is not None and post is None)
                              else 0)) & 0xffffffff
                if not self.data_ok(where):
                    self.fail(chain, '%s: %s %s at %s, outside IRAM and '
                              'I/O' % (self.elf.name(a), mnem, ops,
                                       self.elf.name(where)))
                if post is not None and imm(post) is not None:
                    st[base] = (v + imm(post)) & 0xffffffff
                elif wb and disp is not None:
                    st[base] = where
                elif post is not None or wb:
                    st[base] = None
            else:
                if base != SP:
                    self.unresolved.append('%s: %s %s' %
                                           (self.elf.name(a), mnem, ops))
                if post is not None or wb:
                    st[base] = None
        else:  # ldm, stm, push, pop
            if mnem.startswith(('push', 'pop')):
                return
            base = reg(parts[0])
            v = st[base] if base is not None else None
            if isinstance(v, int):
                if not self.data_ok(v):
                    self.fail(chain, '%s: %s %s at %s, outside IRAM and '
                              'I/O' % (self.elf.name(a), mnem, ops,
                                       self.elf.name(v)))
            elif base != SP:
                self.unresolved.append('%s: %s %s' %
                                       (self.elf.name(a), mnem, ops))
            if parts[0].endswith('!') and base is not None:
                st[base] = None

    def written(self, mnem, ops):
        """registers an instruction other than a branch writes"""
        parts = operands(ops)
        if mnem.startswith(('str', 'stm', 'push', 'cmp', 'cmn', 'tst', 'teq',
                            'msr', 'mcr', 'nop', 'svc', 'swi', 'pld', 'stc',
                            'ldc', 'cdp')):
            return set()
        if mnem.startswith(('ldm', 'pop')):
            return reglist(ops)
        if mnem.startswith('mrc'):
            r = reg(parts[2]) if len(parts) > 2 else None
            return {r} if r is not None else set()
        if mnem.startswith(('umull', 'smull', 'umlal', 'smlal', 'ldrd')):
            r = {reg(parts[0])}
            r.add(reg(parts[1]) if not mnem.startswith('ldrd')
                  else reg(parts[0]) + 1)
            return {x for x in r if x is not None}
        r = reg(parts[0]) if parts else None
        return {r} if r is not None else set()

    def value(self, a, word, mnem, ops, st):
        """the constant an instruction leaves in its register, if any"""
        parts = operands(ops)
        base = re.sub(r'(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)$',
                      '', mnem) if word >> 28 not in (0xe, 0xf) else mnem
        if base in ('mov', 'movs') and len(parts) == 2:
            if imm(parts[1]) is not None:
                return imm(parts[1]) & 0xffffffff
            r = reg(parts[1])
            return st[r] if r is not None else None
        if base in ('mvn', 'mvns') and len(parts) == 2 and \
                imm(parts[1]) is not None:
            return ~imm(parts[1]) & 0xffffffff
        if base == 'ldr' and len(parts) == 2:
            return literal(self.elf, a, parts[1])[0]
        if base in ('add', 'sub', 'orr', 'bic', 'eor', 'and') and \
                len(parts) == 3 and imm(parts[2]) is not None:
            r = reg(parts[1])
            v = st[r] if r is not None else None
            if not isinstance(v, int):
                return None
            k = imm(parts[2]) & 0xffffffff
            return {'add': v + k, 'sub': v - k, 'orr': v | k,
                    'bic': v & ~k, 'eor': v ^ k,
                    'and': v & k}[base] & 0xffffffff
        return None

    def function(self, entry, chain, root, start=None, lr=ENTRY_LR,
                 init=None):
        """follows a function from entry (or start inside it, init the
        registers there); the registers it may leave changed, for its
        callers. self.states: the registers at each instruction"""
        if not root and entry in self.summaries:
            return self.summaries[entry]
        if not root:
            self.summaries[entry] = set(range(16))  # while in progress
        self.reached[entry] = self.elf.name(entry)
        first = start if start is not None else entry
        if init is None:
            init = [None] * 16
            init[LR] = lr
        states = {first: list(init)}
        work = [first]
        writes, saved = set(), set()
        while work:
            a = work.pop()
            st = list(states[a])
            succ = self.step(a, st, chain, root, lr, writes, saved)
            for s, sst in succ:
                if s not in states:
                    states[s] = sst
                    work.append(s)
                else:
                    merged = [x if x == y else None
                              for x, y in zip(states[s], sst)]
                    if merged != states[s]:
                        states[s] = merged
                        work.append(s)
        result = (writes - saved) | {LR}
        if not root:
            self.summaries[entry] = result
        else:
            self.states = states
        return result

    def step(self, a, st, chain, root, lr, writes, saved):
        here = chain + [self.elf.name(a)]
        if a not in self.code:
            self.fail(chain, '%s: not code in IRAM' % self.elf.name(a))
            return []
        size, word, mnem, ops = self.code[a]
        if size != 8:
            self.fail(chain, '%s: not ARM code (%s)' % (self.elf.name(a),
                                                        mnem))
            return []
        if mnem.startswith('.'):
            self.fail(chain, '%s: runs into data' % self.elf.name(a))
            return []
        cond = word >> 28 not in (0xe, 0xf)
        nxt = a + 4
        br = split_branch(mnem)
        parts = operands(ops)

        def returns():
            if root:
                self.fail(chain, '%s: returns, to code in SDRAM' %
                          self.elf.name(a))
            return [(nxt, st)] if cond else []

        def indirect(r, call):
            v = st[r]
            if v == ENTRY_LR and not call:
                return returns()
            if v == CALLER_LR or (root and r == LR and not call):
                return returns()
            if isinstance(v, int) and self.in_iram_code(v & ~1):
                if call:
                    return self.call(v & ~1, a, st, here, writes)
                return [(v & ~1, st)] + ([(nxt, st)] if cond else [])
            if root and not call and v != ENTRY_LR:
                self.exits.append('%s: %s %s = %s' % (
                    self.elf.name(a), mnem, ops,
                    '%#x' % v if isinstance(v, int) else
                    'not a constant (the new firmware\'s start)'))
                return [(nxt, st)] if cond else []
            self.fail(chain, '%s: %s %s, to %s' % (
                self.elf.name(a), mnem, ops,
                self.elf.name(v) if isinstance(v, int) else 'unknown'))
            return []

        if br in ('b', 'bl') or (br == 'blx' and reg(parts[0]) is None):
            target = int(parts[0].split()[0], 16)
            if not self.in_iram_code(target):
                self.fail(here, '%s outside IRAM' % self.elf.name(target))
                if br == 'b':
                    return [(nxt, st)] if cond else []
                writes |= set(range(15))
                return [(nxt, [None] * 15 + [st[PC]])]
            if br == 'b':
                return [(target, st)] + ([(nxt, st)] if cond else [])
            return self.call(target, a, st, here, writes)
        if br in ('bx', 'blx'):
            return indirect(reg(parts[0]), br == 'blx')

        regs_w = self.written(mnem, ops)
        if mnem.startswith('push') or (mnem.startswith('stmdb') and
                                       parts[0] == 'sp!'):
            saved |= reglist(ops)
        if mnem.startswith(('ldr', 'str', 'ldm', 'stm', 'push', 'pop')):
            self.access(chain, a, st, mnem, ops)
        if PC in regs_w:
            if mnem.startswith('pop') or (mnem.startswith('ldm') and
                                          parts[0] == 'sp!') or \
                    re.match(r'ldr\w*$', mnem) and \
                    re.match(r'\[\s*sp\s*\]', parts[1]):
                return returns()
            if re.match(r'ldr\w*$', mnem):
                target, from_pc = literal(self.elf, a, parts[1])
                if from_pc:
                    if target is None or not self.in_iram_code(target & ~1):
                        self.fail(here, 'ldr pc to %s outside IRAM' %
                                  (self.elf.name(target)
                                   if target is not None else 'unknown'))
                        return [(nxt, st)] if cond else []
                    return [(target & ~1, st)] + \
                        ([(nxt, st)] if cond else [])
            if re.match(r'movs?\w*$', mnem) and reg(parts[1]) is not None:
                return indirect(reg(parts[1]), False)
            self.fail(chain, '%s: %s %s writes pc' %
                      (self.elf.name(a), mnem, ops))
            return []
        v = self.value(a, word, mnem, ops, st) if len(regs_w) == 1 else None
        for r in regs_w:
            writes.add(r)
            if r == LR and (mnem.startswith('pop') or
                            mnem.startswith('ldm')):
                st[r] = lr  # the saved return address back
            else:
                st[r] = None if cond and st[r] != v else v
        return [(nxt, st)]

    def call(self, target, a, st, here, writes):
        clobbered = self.function(target, here, False)
        writes |= clobbered
        after = list(st)
        for r in clobbered:
            after[r] = None
        return [(a + 4, after)]


def cop_answer(elf, code, iram, data, io, cop):
    """rolo_restart_cop()'s cpu_reply = 1, after which the CPU copies, and
    the registers there; before it SDRAM still holds this firmware"""
    reply = elf.symbol('cpu_reply')
    if reply is None:
        return None
    pre = Checker(elf, code, (iram['addr'], iram['addr'] + iram['size']),
                  data, io)
    pre.function(cop[0], ['rolo_restart_cop'], True, lr=CALLER_LR)
    for a in sorted(pre.states):
        _, _, mnem, ops = code[a]
        parts = operands(ops)
        if not re.match(r'strb(al)?$', mnem) or len(parts) != 2:
            continue
        m = re.match(r'\[\s*(\w+)\s*(?:,\s*(#[-\w]+))?\s*\]$', parts[1])
        st = pre.states[a]
        if not m or reg(m.group(1)) is None:
            continue
        base = st[reg(m.group(1))]
        if not isinstance(base, int):
            continue
        where = base + (imm(m.group(2)) if m.group(2) else 0)
        if where == reply[0] and st[reg(parts[0])] == 1:
            return a, st
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('elf')
    ap.add_argument('--objdump', default=None,
                    help='arm-elf-eabi-objdump by default, from PATH')
    ap.add_argument('-v', '--verbose', action='store_true',
                    help='also list the accesses through registers it '
                    'cannot work out')
    args = ap.parse_args()
    objdump = args.objdump or shutil.which('arm-elf-eabi-objdump')
    if not objdump:
        print('no arm-elf-eabi-objdump: put the toolchain on PATH or give '
              '--objdump', file=sys.stderr)
        return 2
    elf = Elf(args.elf)
    iram = elf.section('.iram')
    if iram is None:
        print('%s: no .iram section' % args.elf, file=sys.stderr)
        return 2
    mb = iram['addr'] >> 20
    if mb not in TARGETS:
        print('%s: .iram at %#x, an IRAM this does not know' %
              (args.elf, iram['addr']), file=sys.stderr)
        return 2
    target, io = TARGETS[mb]
    data = [(s['addr'], s['addr'] + s['size']) for s in elf.sections
            if s['flags'] & 2 and s['size'] and s['addr'] >> 20 == mb]
    code = disassemble(objdump, args.elf, iram)
    chk = Checker(elf, code, (iram['addr'], iram['addr'] + iram['size']),
                  data, io)
    print('%s: %s, IRAM code %#x-%#x, IRAM %s' % (
        args.elf, target, iram['addr'], iram['addr'] + iram['size'],
        ', '.join('%#x-%#x' % r for r in sorted(data))))

    rr = elf.symbol('rolo_restart')
    if rr is None or not chk.in_iram_code(rr[0]):
        print('rolo_restart: not in .iram' if rr else 'no rolo_restart')
        return 1 if rr else 2
    copy = None
    addrs = [x for x in sorted(code) if rr[0] <= x < rr[0] + rr[1]]
    for i, x in enumerate(addrs):
        m = code[x][2]
        if re.match(r'ldrb(al)?$', m):
            r = operands(code[x][3])[0]
            for y in addrs[i + 1:i + 4]:
                if re.match(r'strb(al)?$', code[y][2]) and \
                        operands(code[y][3])[0] == r:
                    copy = x
                    break
        if copy is not None:
            break
    if copy is None:
        print('rolo_restart: no byte copy loop found', file=sys.stderr)
        return 2
    print('rolo_restart: the copy at %s' % elf.name(copy))
    chk.function(rr[0], ['rolo_restart'], True, start=copy, lr=CALLER_LR)
    cop = elf.symbol('rolo_restart_cop')
    if cop is not None:
        if not chk.in_iram_code(cop[0]):
            chk.fail(['rolo_restart_cop'], 'not in .iram')
        else:
            answer = cop_answer(elf, code, iram, data, io, cop)
            if answer is None:
                print('rolo_restart_cop: no store of 1 to cpu_reply found',
                      file=sys.stderr)
                return 2
            print('rolo_restart_cop: its answer at %s' %
                  elf.name(answer[0]))
            chk.function(cop[0], ['rolo_restart_cop'], True,
                         start=answer[0], lr=CALLER_LR, init=answer[1])
    elif target == 'PortalPlayer':
        print('no rolo_restart_cop (a single-core build?)')

    for e in sorted(set(chk.reached) - {rr[0]} -
                    ({cop[0]} if cop else set())):
        print('reached: %s' % chk.reached[e])
    for e in chk.exits:
        print('exit: %s' % e)
    if args.verbose:
        for u in sorted(set(chk.unresolved)):
            print('through a register: %s' % u)
    for f in chk.failures:
        print('FAIL: %s' % f)
    print('FAIL' if chk.failures else 'PASS')
    return 1 if chk.failures else 0


if __name__ == '__main__':
    sys.exit(main())
