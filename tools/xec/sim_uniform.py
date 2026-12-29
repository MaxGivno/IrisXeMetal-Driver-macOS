#!/usr/bin/env python3
"""llvm.assume(air.is_uniform(x)), as in the MPS CNN kernels (v0.70.56, #8): the assume must not turn the code after
it into `unreachable`, and a kernel that branches on is_uniform must still take its general path.
Usage: sim_uniform.py <xec_test> <llvm-as> <work dir>"""
import sys, os, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xesim import run_kernel, load_bin
XEC, AS, D = sys.argv[1:4]
A, B = 0x100000, 0x200000
LL = '''target triple = "air64-apple-macosx15.7.0"
declare i1 @air.is_uniform.i32(i32)
declare void @llvm.assume(i1)
define void @uniform(ptr addrspace(1) %in, ptr addrspace(1) %out, i32 %gid) {
entry:
  %g = zext i32 %gid to i64
  %pi = getelementptr inbounds i32, ptr addrspace(1) %in, i64 %g
  %x = load i32, ptr addrspace(1) %pi, align 4
  %po = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %g
  %u0 = call i1 @air.is_uniform.i32(i32 %x)
  call void @llvm.assume(i1 %u0)
  %k = and i32 %x, 1
  %z = icmp eq i32 %k, 0
  br i1 %z, label %a, label %b
a:
  %ua = call i1 @air.is_uniform.i32(i32 %k)
  call void @llvm.assume(i1 %ua)
  %va = add i32 %x, 11
  br label %m
b:
  %ub = call i1 @air.is_uniform.i32(i32 %x)
  br i1 %ub, label %fast, label %slow
fast:
  br label %m
slow:
  %vb = mul i32 %x, 7
  br label %m
m:
  %r = phi i32 [ %va, %a ], [ 0, %fast ], [ %vb, %slow ]
  store i32 %r, ptr addrspace(1) %po, align 4
  ret void
}
!air.kernel = !{!10}
!1 = !{}
!2 = !{!3, !4, !5}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1}
!5 = !{i32 2, !"air.thread_position_in_grid"}
!10 = !{ptr @uniform, !1, !2}
'''
p = os.path.join(D, 'uniform')
if os.path.exists(p + '.bin'): os.remove(p + '.bin')
with open(p + '.ll', 'w') as f: f.write(LL)
subprocess.run([AS, p + '.ll', '-o', p + '.bc'], check=True)
r = subprocess.run([XEC, p + '.bc', 'uniform', p + '.bin'], capture_output=True, text=True)
if r.returncode: print('NOT COMPILED: ' + r.stdout.strip()); sys.exit(1)
inp = [(i * 2654435761 + 12345) & 0xffffffff for i in range(80)]
mem, st = run_kernel(load_bin(p + '.bin'), 72, 24, [(A, inp), (B, [0xEEEEEEEE] * 80)])
bad = [i for i in range(72) if mem[B + 4 * i] != (inp[i] * 7 if inp[i] & 1 else inp[i] + 11) & 0xffffffff]
bad += [i for i in range(72, 80) if mem[B + 4 * i] != 0xEEEEEEEE]
print('uniform     %s (%d instructions run)' % ('OK' if not bad else 'WRONG %d, first lane %d' % (len(bad), bad[0]), st))
sys.exit(1 if bad else 0)
