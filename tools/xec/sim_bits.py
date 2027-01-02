#!/usr/bin/env python3
"""extract_bits / insert_bits (v0.70.79, Maps' ground shader): offset and bits known only at run time and as constants,
signed and unsigned. bits = 0 and bits = 32 are legal in Metal, but an EU shift by 32 is a shift by 0.
Usage: sim_bits.py <xec_test> <llvm-as> <work dir>"""
import sys, os, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xesim import run_kernel, load_bin
XEC, AS, D = sys.argv[1:4]
A, B = 0x100000, 0x200000
M = 0xffffffff
def ext(x, o, n, s, w=32):
    r = (x >> o) & ((1 << n) - 1)
    if s and n and r >> (n - 1): r -= 1 << n
    return r & ((1 << w) - 1)
def ins(b, x, o, n):
    m = ((1 << n) - 1) << o
    return (b & ~m | (x << o) & m) & M
CONST = [(0, 32), (0, 0), (5, 11), (31, 1), (24, 8)]
body, want = '', []
def add(expr, f):
    global body
    k = len(want); want.append(f)
    body += expr.replace('%r', '%%r%d' % k).replace('%h', '%%h%d' % k) + '''  %%q%d = getelementptr inbounds i32, ptr addrspace(1) %%out, i64 %%g%d
  store i32 %%r%d, ptr addrspace(1) %%q%d, align 4
''' % (k, k, k, k)
for s in 'us':
    add('  %%r = call i32 @air.extract_bits.%s.i32(i32 %%x, i32 %%o, i32 %%n)\n' % s, lambda x, o, n, s=s: ext(x, o, n, s == 's'))
    for co, cn in CONST:
        add('  %%r = call i32 @air.extract_bits.%s.i32(i32 %%x, i32 %d, i32 %d)\n' % (s, co, cn),
            lambda x, o, n, s=s, co=co, cn=cn: ext(x, co, cn, s == 's'))
    add('  %%h = call i16 @air.extract_bits.%s.i16(i16 %%xh, i32 3, i32 9)\n  %%r = zext i16 %%h to i32\n' % s,
        lambda x, o, n, s=s: ext(x & 0xffff, 3, 9, s == 's', 16))
    add('  %%r = call i32 @air.insert_bits.%s.i32(i32 305419896, i32 %%x, i32 %%o, i32 %%n)\n' % s, lambda x, o, n: ins(305419896, x, o, n))
    for co, cn in CONST:
        add('  %%r = call i32 @air.insert_bits.%s.i32(i32 305419896, i32 %%x, i32 %d, i32 %d)\n' % (s, co, cn),
            lambda x, o, n, co=co, cn=cn: ins(305419896, x, co, cn))
K = len(want)
idx = ''.join('  %%g%d = add i64 %%g0, %d\n' % (k, k) for k in range(1, K))
LL = 'target triple = "air64-apple-macosx15.7.0"\n'
for s in 'us':
    LL += 'declare i32 @air.extract_bits.%s.i32(i32, i32, i32)\ndeclare i16 @air.extract_bits.%s.i16(i16, i32, i32)\n' % (s, s)
    LL += 'declare i32 @air.insert_bits.%s.i32(i32, i32, i32, i32)\n' % s
LL += '''define void @bits(ptr addrspace(1) %%in, ptr addrspace(1) %%out, i32 %%gid) {
  %%g = zext i32 %%gid to i64
  %%i0 = mul i64 %%g, 3
  %%i1 = add i64 %%i0, 1
  %%i2 = add i64 %%i0, 2
  %%p0 = getelementptr inbounds i32, ptr addrspace(1) %%in, i64 %%i0
  %%p1 = getelementptr inbounds i32, ptr addrspace(1) %%in, i64 %%i1
  %%p2 = getelementptr inbounds i32, ptr addrspace(1) %%in, i64 %%i2
  %%x = load i32, ptr addrspace(1) %%p0, align 4
  %%o = load i32, ptr addrspace(1) %%p1, align 4
  %%n = load i32, ptr addrspace(1) %%p2, align 4
  %%xh = trunc i32 %%x to i16
  %%g0 = mul i64 %%g, %d
%s%s  ret void
}
!air.kernel = !{!10}
!1 = !{}
!2 = !{!3, !4, !5}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1}
!5 = !{i32 2, !"air.thread_position_in_grid"}
!10 = !{ptr @bits, !1, !2}
''' % (K, idx, body)
p = os.path.join(D, 'bits')
if os.path.exists(p + '.bin'): os.remove(p + '.bin')
with open(p + '.ll', 'w') as f: f.write(LL)
subprocess.run([AS, p + '.ll', '-o', p + '.bc'], check=True)
r = subprocess.run([XEC, p + '.bc', 'bits', p + '.bin'], capture_output=True, text=True)
if r.returncode: print('NOT COMPILED: ' + r.stdout.strip()); sys.exit(1)
cases = [(0, 0), (0, 32), (31, 1), (32, 0), (7, 0), (1, 31), (16, 16), (0, 1), (4, 9)]
N = 72; inp = []
for i in range(N): inp += [(i * 2654435761 + 0x9abcdef1) & M, *cases[i % len(cases)]]
mem, st = run_kernel(load_bin(p + '.bin'), N, 24, [(A, inp), (B, [0xEEEEEEEE] * (N * K))])
bad = [(i, k) for i in range(N) for k in range(K) if mem[B + 4 * (i * K + k)] != want[k](*inp[3 * i:3 * i + 3])]
print('bits        %s (%d results, %d instructions run)' % ('OK' if not bad else 'WRONG %d, first (lane, test) %s' % (len(bad), bad[0]), N * K, st))
sys.exit(1 if bad else 0)
