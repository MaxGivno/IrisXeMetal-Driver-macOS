#!/usr/bin/env python3
"""[[clip_distance]] in a vertex function (v0.70.83, Maps' satellite view): the GPU's clipper reads the distances from
the vertex output slots 2 and 3, so they must be there and the varyings must move behind them; without clip distances the
varyings stay at slot 2, where every other pipeline expects them.
Usage: sim_clip.py <xec_render> <llvm-as> <work dir>"""
import sys, os, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xesim import Sim, load_bin, f2u, u2f
XEC, AS, D = sys.argv[1:4]

def source(n, order):
    clip = '[%d x float]' % n
    types = {'pos': '<4 x float>', 'clip': clip, 'uv': '<2 x float>'}
    md = {'pos': '!{!"air.position", !"air.arg_type_name", !"float4"}',
          'clip': '!{!"air.clip_distance", !"air.clip_distance_array_size", i32 %d, !"air.arg_type_name", !"float"}' % n,
          'uv': '!{!"air.vertex_output", !"generated(2uvDv2_f)", !"air.arg_type_name", !"float2"}'}
    rt = '<{ %s }>' % ', '.join(types[k] for k in order)
    body, last = [], 'undef'
    for k in range(n):                       # distance k = p.x * (k + 1) + p.y
        body += ['%%m%d = fmul float %%x, %s' % (k, '%.1f' % (k + 1)), '%%d%d = fadd float %%m%d, %%y' % (k, k),
                 '%%a%d = insertvalue %s %s, float %%d%d, %d' % (k, clip, last, k, k)]
        last = '%%a%d' % k
    val = {'pos': '%p', 'clip': last, 'uv': '%uv'}
    prev = 'undef'
    for i, k in enumerate(order):
        body.append('%%r%d = insertvalue %s %s, %s %s, %d' % (i, rt, prev, types[k], val[k], i)); prev = '%%r%d' % i
    return '''target triple = "air64-apple-macosx15.7.0"
define %s @v(<4 x float> %%p, <2 x float> %%uv) {
  %%x = extractelement <4 x float> %%p, i64 0
  %%y = extractelement <4 x float> %%p, i64 1
  %s
  ret %s %s
}
!air.vertex = !{!0}
!0 = !{ptr @v, !1, !2}
!1 = !{%s}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4"}
!4 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float2"}
%s
''' % (rt, '\n  '.join(body), rt, prev, ', '.join('!%d' % (10 + i) for i in range(len(order))),
       '\n'.join('!%d = %s' % (10 + i, md[k]) for i, k in enumerate(order)))

def run(n, order):
    b = os.path.join(D, 'clip%d' % n)
    open(b + '.ll', 'w').write(source(n, order))
    subprocess.check_call([AS, b + '.ll', '-o', b + '.bc'])
    out = subprocess.run([XEC, b + '.bc', 'v', b + '.bin'], stdout=subprocess.PIPE, universal_newlines=True)
    if out.returncode: sys.exit('clip distances %d: %s' % (n, out.stdout))
    grf = int(out.stdout.split('grfStart ')[1].split()[0]) + int(out.stdout.split('push ')[1].split()[0])
    vert = lambda l: [l - 3.5, 2.0 * l, 0.25, 1.0, 10.0 + l, 20.0 + l, 0.0, 0.0]       # position, uv
    pay = {grf + c: [f2u(vert(l)[c]) for l in range(8)] for c in range(8)}
    t = Sim(load_bin(b + '.bin'), None).run(pay)
    first, bad = (4 if n else 2), 0
    for l in range(8):
        v = vert(l)
        want = {4 + c: v[c] for c in range(4)}
        want.update({4 * first + c: v[4 + c] for c in range(2)})
        if n: want.update({8 + k: v[0] * (k + 1) + v[1] if k < n else 0.0 for k in range(8)})
        for reg, x in want.items():
            got = u2f(t.urb[reg][l]) if reg in t.urb else None
            if got != x: bad += 1; print('clip distances %d, vertex %d, output %d: %s, expected %s' % (n, l, reg, got, x))
    return bad

bad = run(0, ['pos', 'uv']) + run(1, ['pos', 'clip', 'uv']) + run(6, ['uv', 'pos', 'clip']) + run(8, ['clip', 'pos', 'uv'])
print('clip distance FAILED' if bad else 'clip distance OK')
sys.exit(1 if bad else 0)
