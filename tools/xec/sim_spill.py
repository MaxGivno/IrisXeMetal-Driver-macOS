#!/usr/bin/env python3
"""Compute kernels that need more registers than there are (v0.70.59, #8: the MPS cnnConvArray kernels): values are
kept in scratch memory and must come back unchanged, also
  loop:  when a value is last read inside a loop (its place must not be used again before the loop ends),
  share: when a vector is built from values that were read back (they must stay in their registers).
Usage: sim_spill.py <xec_test> <llvm-as> <work dir>"""
import sys, os, re, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xesim import run_kernel, load_bin
XEC, AS, D = sys.argv[1:4]
A, B, SCRATCH = 0x100000, 0x200000, 0x1000000
M = 0xffffffff
N, T, V, LANES = 130, 100, 4, 24       # values live before the loop, values live at once inside it, vectors, threads

def kernel(name):
    L = []
    for i in range(N):
        L += ['  %%i%d = add i32 %%gid, %d' % (i, i), '  %%q%d = zext i32 %%i%d to i64' % (i, i),
              '  %%p%d = getelementptr inbounds i32, ptr addrspace(1) %%in, i64 %%q%d' % (i, i),
              '  %%x%d = load i32, ptr addrspace(1) %%p%d, align 4' % (i, i)]
    if name == 'loop':                                   # every x is last read at the top of the loop, then T values
        L += ['  br label %loop', 'loop:', '  %n = phi i32 [ 0, %entry ], [ %n1, %loop ]',
              '  %acc = phi i32 [ 0, %entry ], [ %u' + str(T - 1) + ', %loop ]']
        prev = '%acc'
        for i in range(N): L += ['  %%m%d = mul i32 %s, 3' % (i, prev), '  %%s%d = add i32 %%m%d, %%x%d' % (i, i, i)]; prev = '%%s%d' % i
        for i in range(T): L += ['  %%t%d = mul i32 %s, %d' % (i, prev, 2 * i + 3)]
        for i in range(T): L += ['  %%u%d = xor i32 %s, %%t%d' % (i, prev, i)]; prev = '%%u%d' % i
        L += ['  %n1 = add i32 %n, 1', '  %c = icmp ult i32 %n1, 3', '  br i1 %c, label %loop, label %end', 'end:',
              '  store i32 %s, ptr addrspace(1) %%out0, align 4' % prev]
    else:                                                # the first values, spilled by now, make up vectors
        prev = '%gid'
        for i in range(4 * V, N): L += ['  %%m%d = mul i32 %s, 3' % (i, prev), '  %%s%d = add i32 %%m%d, %%x%d' % (i, i, i)]; prev = '%%s%d' % i
        for k in range(V):
            v = 'undef'
            for j in range(4): L.append('  %%v%d_%d = insertelement <4 x i32> %s, i32 %%x%d, i32 %d' % (k, j, v, 4 * k + j, j)); v = '%%v%d_%d' % (k, j)
            L += ['  %%o%d = getelementptr inbounds <4 x i32>, ptr addrspace(1) %%out0, i64 %d' % (k, k),
                  '  store <4 x i32> %s, ptr addrspace(1) %%o%d, align 4' % (v, k)]
        L += ['  %%ol = getelementptr inbounds i32, ptr addrspace(1) %%out0, i64 %d' % (4 * V),
              '  store i32 %s, ptr addrspace(1) %%ol, align 4' % prev]
    return '''target triple = "air64-apple-macosx15.7.0"
define void @%s(ptr addrspace(1) %%in, ptr addrspace(1) %%out, i32 %%gid) {
entry:
  %%go = mul i32 %%gid, %d
  %%g = zext i32 %%go to i64
  %%out0 = getelementptr inbounds i32, ptr addrspace(1) %%out, i64 %%g
%s
  ret void
}
!air.kernel = !{!10}
!1 = !{}
!2 = !{!3, !4, !5}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1}
!5 = !{i32 2, !"air.thread_position_in_grid"}
!10 = !{ptr @%s, !1, !2}
''' % (name, OUT, '\n'.join(L), name)

OUT = 4 * V + 1                                          # dwords per thread
def want(name, inp, g):
    x = inp[g:g + N]
    if name == 'share':
        a = g
        for v in x[4 * V:]: a = (a * 3 + v) & M
        return x[:4 * V] + [a]
    a = 0
    for _ in range(3):
        for v in x: a = (a * 3 + v) & M
        s = a
        for i in range(T): a ^= (s * (2 * i + 3)) & M
    return [a] + [0xEEEEEEEE] * (OUT - 1)

ok = True
inp = [(i * 2654435761 + 12345) & M for i in range(LANES + N)]
for name in ('loop', 'share'):
    p = os.path.join(D, 'spill_' + name)
    if os.path.exists(p + '.bin'): os.remove(p + '.bin')
    with open(p + '.ll', 'w') as f: f.write(kernel(name))
    subprocess.run([AS, p + '.ll', '-o', p + '.bc'], check=True)
    r = subprocess.run([XEC, p + '.bc', name, p + '.bin'], capture_output=True, text=True)
    m = re.search(r'private (\d+) bytes.*\[spilled (\d+)', r.stdout)
    if r.returncode or not m:
        print('%-6s NOT COMPILED with spilling: %s' % (name, r.stdout.strip())); ok = False; continue
    scratch = [0xEEEEEEEE] * (4096 * 8 * int(m[1]) // 4 // 64)       # the simulator uses low thread ids only
    mem, st = run_kernel(load_bin(p + '.bin'), LANES, LANES, [(A, inp), (B, [0xEEEEEEEE] * (LANES * OUT)), (0, []), (0, []), (0, []),
                                                              (SCRATCH, scratch)])
    bad = [i for i in range(LANES) if [mem[B + 4 * (i * OUT + k)] for k in range(OUT)] != want(name, inp, i)]
    print('%-6s %s (%s values spilled, %s bytes, %d instructions run)' % (name, 'OK' if not bad else 'WRONG %d, first lane %d' % (len(bad), bad[0]), m[2], m[1], st))
    ok &= not bad
print('ALL OK' if ok else 'FAILED')
sys.exit(0 if ok else 1)
