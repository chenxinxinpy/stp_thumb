#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成 step_core 的回归夹具（.stp）。纯标准库，输出确定（同参数同字节）。

    python gen_fixtures.py            # 全部生成到 ./fixtures
    python gen_fixtures.py --dir X    # 指定输出目录
    python gen_fixtures.py --faces 5300 --dense-only

夹具用途：
  dense.stp          5300 个 B 样条密集面（≈20 MB）   —— 性能基准（P0/P1/P3）
  assembly.stp       2 个实例的装配件（MAPPED_ITEM）  —— 装配变换（P2）
  assembly_cdsr.stp  同上，用 CDSR + ITEM_DEFINED_TRANSFORMATION 表达 —— 装配变换（P2）
  holes.stp          带 1 个通孔的板（FACE_BOUND 内环）—— 内孔挖空（P2）

预期（验收断言写在 tests/run.sh）：
  assembly*.stp     包围盒 400 × 80 × 40 mm（单实例是 100 × 80 × 40）
  holes.stp         孔中心像素为背景色
"""
import argparse
import math
import os


class Writer:
    def __init__(self):
        self.lines = []
        self._id = 0

    def add(self, body):
        self._id += 1
        self.lines.append(f"#{self._id}={body};")
        return self._id

    def header(self, name, schema="AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }"):
        self.lines.append("ISO-10303-21;")
        self.lines.append("HEADER;")
        self.lines.append("FILE_DESCRIPTION(('%s'),'2;1');" % name)
        self.lines.append(
            "FILE_NAME('%s','2026-12-15T10:00:00',('step_core tests'),('Trae'),'gen_fixtures.py','gen','');" % name
        )
        self.lines.append("FILE_SCHEMA(('%s'));" % schema)
        self.lines.append("ENDSEC;")
        self.lines.append("DATA;")

    def footer(self):
        self.lines.append("ENDSEC;")
        self.lines.append("END-ISO-10303-21;")
        return "\n".join(self.lines) + "\n"

    # ---------- 几何小工具 ----------
    def pt(self, x, y, z):
        return self.add(f"CARTESIAN_POINT('',({x:.10f},{y:.10f},{z:.10f}))")

    def dir_(self, x, y, z):
        n = math.sqrt(x * x + y * y + z * z) or 1.0
        return self.add(f"DIRECTION('',({x / n:.10f},{y / n:.10f},{z / n:.10f}))")

    def vertex(self, x, y, z):
        return self.add(f"VERTEX_POINT('',#{self.pt(x, y, z)})")

    def line(self, p, q):
        """返回 EDGE_CURVE（直线段）。p/q 为 (x,y,z)。"""
        v1 = self.vertex(*p)
        v2 = self.vertex(*q)
        d = self.dir_(q[0] - p[0], q[1] - p[1], q[2] - p[2])
        vec = self.add(f"VECTOR('',#{d},1.0)")
        ln = self.add(f"LINE('',#{self.pt(*p)},#{vec})")
        return self.add(f"EDGE_CURVE('',#{v1},#{v2},#{ln},.T.)")

    def circle_edge(self, center, axis, ref, radius, start_ang, end_ang, same_sense=True):
        """整圆/圆弧边。center/axis/ref 为三元组，角度用弧度。"""
        c = self.pt(*center)
        a = self.dir_(*axis)
        r = self.dir_(*ref)
        pl = self.add(f"AXIS2_PLACEMENT_3D('',#{c},#{a},#{r})")
        cr = self.add(f"CIRCLE('',#{pl},{radius:.10f})")
        # 端点
        def at(t):
            ux, uy, uz = ref
            nx, ny, nz = axis
            # v = axis × ref
            vx = ny * uz - nz * uy
            vy = nz * ux - nx * uz
            vz = nx * uy - ny * ux
            return (
                center[0] + radius * (ux * math.cos(t) + vx * math.sin(t)),
                center[1] + radius * (uy * math.cos(t) + vy * math.sin(t)),
                center[2] + radius * (uz * math.cos(t) + vz * math.sin(t)),
            )
        p1, p2 = at(start_ang), at(end_ang)
        v1 = self.vertex(*p1)
        v2 = self.vertex(*p2)
        return self.add(f"EDGE_CURVE('',#{v1},#{v2},#{cr},{'.T.' if same_sense else '.F.'})")

    def loop(self, edge_ids):
        oe = [self.add(f"ORIENTED_EDGE('',*,*,#{e},.T.)") for e in edge_ids]
        return self.add("EDGE_LOOP('',(%s))" % ",".join("#%d" % o for o in oe))

    def plane(self, origin, normal, refdir):
        c = self.pt(*origin)
        a = self.dir_(*normal)
        r = self.dir_(*refdir)
        return self.add(f"AXIS2_PLACEMENT_3D('',#{c},#{a},#{r})")

    def face(self, outer_loop, inner_loops, surface):
        bounds = [self.add(f"FACE_OUTER_BOUND('',#{outer_loop},.T.)")]
        for lp in inner_loops:
            bounds.append(self.add(f"FACE_BOUND('',#{lp},.T.)"))
        return self.add(
            "ADVANCED_FACE('',(%s),#%d,.T.)" % (",".join("#%d" % b for b in bounds), surface)
        )


def box(w, d, h):
    """返回 (面 id 列表, 顶点坐标盒)；原点在 (0,0,0)。"""
    return None


# --------------------------------------------------------------------- dense
def gen_dense(path, nfaces):
    """B 样条密集面：每面 4 条三次 B 样条边 + 4×4 B 样条曲面控制点。"""
    W = Writer()
    W.header("dense")
    ctx = W.add("APPLICATION_CONTEXT('core data for automotive mechanical design processes')")
    W.add(f"APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#{ctx})")
    pctx = W.add(f"PRODUCT_CONTEXT('',#{ctx},'mechanical')")
    prod = W.add(f"PRODUCT('dense','dense','',(#{pctx}))")
    side = int(math.sqrt(nfaces)) + 1
    bits = max(1, (nfaces - 1).bit_length())
    for f in range(nfaces):
        # 位反转打散：让「前 N 个面」在空间上铺满整个包围盒
        rev = 0
        for b in range(bits):
            rev = (rev << 1) | ((f >> b) & 1)
        rev >>= 1
        ix, iy = rev % side, rev // side
        x0, y0 = ix * 12.0, iy * 12.0
        z = 0.5 * math.sin(ix * 0.7) + 0.3 * math.cos(iy * 0.9)
        corners = [(x0, y0, z), (x0 + 10, y0, z), (x0 + 10, y0 + 10, z), (x0, y0 + 10, z)]
        vid = [W.vertex(*c) for c in corners]
        edges = []
        for k in range(4):
            p1, p2 = corners[k], corners[(k + 1) % 4]
            cps = []
            for t in (0.0, 1 / 3, 2 / 3, 1.0):
                cx = p1[0] + (p2[0] - p1[0]) * t
                cy = p1[1] + (p2[1] - p1[1]) * t
                cz = p1[2] + (p2[2] - p1[2]) * t + 0.15 * math.sin(math.pi * t)
                cps.append(W.pt(cx, cy, cz))
            crv = W.add(
                "B_SPLINE_CURVE_WITH_KNOTS('',3,(%s),.UNSPECIFIED.,.F.,.F.,(4,4),(0.0,1.0),.UNSPECIFIED.)"
                % ",".join("#%d" % c for c in cps)
            )
            edges.append(W.add(f"EDGE_CURVE('',#{vid[k]},#{vid[(k + 1) % 4]},#{crv},.T.)"))
        lp = W.loop(edges)
        sps = []
        for a in range(4):
            for b in range(4):
                sps.append(
                    W.pt(x0 + 10.0 * b / 3, y0 + 10.0 * a / 3, z + 0.20 * math.sin(a * 1.1) * math.cos(b * 1.3))
                )
        surf = W.add(
            "B_SPLINE_SURFACE_WITH_KNOTS('',3,3,((%s),(%s),(%s),(%s)),.UNSPECIFIED.,.F.,.F.,.F.,"
            "(4,4),(4,4),(0.0,1.0),(0.0,1.0),.UNSPECIFIED.)"
            % tuple(",".join("#%d" % s for s in sps[i * 4:(i + 1) * 4]) for i in range(4))
        )
        W.face(lp, [], surf)
    data = W.footer()
    open(path, "w", encoding="ascii").write(data)
    return len(data)


# ---------------------------------------------------------------- 同步零件体
def emit_part(W, cx, cy, cz, sx, sy, sz, solid_rep_hook=None):
    """在 (cx,cy,cz) 处生成 100×80×40 之类的长方体 B-rep，返回 (face_ids, solid_id, shell_id)。"""
    x0, y0, z0 = cx - sx / 2, cy - sy / 2, cz - sz / 2
    x1, y1, z1 = x0 + sx, y0 + sy, z0 + sz
    c = [
        (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
        (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1),
    ]
    faces = []
    quads = [
        (0, 3, 2, 1),  # bottom
        (4, 5, 6, 7),  # top
        (0, 1, 5, 4),  # front
        (1, 2, 6, 5),  # right
        (2, 3, 7, 6),  # back
        (3, 0, 4, 7),  # left
    ]
    for q in quads:
        edges = [W.line(c[q[k]], c[q[(k + 1) % 4]]) for k in range(4)]
        lp = W.loop(edges)
        a, b_, cc = c[q[0]], c[q[1]], c[q[2]]
        nx = (b_[1] - a[1]) * (cc[2] - a[2]) - (b_[2] - a[2]) * (cc[1] - a[1])
        ny = (b_[2] - a[2]) * (cc[0] - a[0]) - (b_[0] - a[0]) * (cc[2] - a[2])
        nz = (b_[0] - a[0]) * (cc[1] - a[1]) - (b_[1] - a[1]) * (cc[0] - a[0])
        surf = W.plane(a, (nx, ny, nz), (1, 0, 0) if abs(nz) < 0.9 else (1, 0, 0))
        faces.append(W.face(lp, [], surf))
    shell = W.add("CLOSED_SHELL('',(%s))" % ",".join("#%d" % f for f in faces))
    solid = W.add(f"MANIFOLD_SOLID_BREP('part',#{shell})")
    return faces, solid


def placement(W, origin, axis=(0, 0, 1), ref=(1, 0, 0)):
    return W.add(f"AXIS2_PLACEMENT_3D('',#{W.pt(*origin)},#{W.dir_(*axis)},#{W.dir_(*ref)})")


def gen_assembly(path, mode):
    """2 个实例的装配件：单实例 100×80×40，第二实例沿 +X 偏移 300。
    期望包围盒 400×80×40；旧实现只会画出 100×80×40。"""
    W = Writer()
    W.header("assembly-" + mode)
    ctx = W.add("APPLICATION_CONTEXT('core data for automotive mechanical design processes')")
    W.add(f"APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#{ctx})")
    W.add(f"(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#0))"
          "GLOBAL_UNIT_ASSIGNED_CONTEXT((#0)))")  # 占位，解析器不依赖
    # --- 零件本体（局部坐标 0..100 / 0..80 / 0..40）
    _, solid = emit_part(W, 50, 40, 20, 100, 80, 40)
    part_rep = W.add(f"SHAPE_REPRESENTATION('part',(#%d),$)" % solid)
    # --- 装配根
    origin = placement(W, (0, 0, 0))
    tgt1 = placement(W, (0, 0, 0))
    tgt2 = placement(W, (300, 0, 0))
    items = []
    if mode == "mapped":
        for tgt in (tgt1, tgt2):
            rmap = W.add(f"REPRESENTATION_MAP(#{origin},#{part_rep})")
            items.append(W.add(f"MAPPED_ITEM('',#{rmap},#{tgt})"))
        asm_rep = W.add("SHAPE_REPRESENTATION('asm',(%s),$)" % ",".join("#%d" % i for i in items))
    else:
        asm_rep = W.add("SHAPE_REPRESENTATION('asm',(),$)")
        for tgt in (tgt1, tgt2):
            idt = W.add(f"ITEM_DEFINED_TRANSFORMATION('','',#{tgt},#{origin})")
            rr = W.add(
                f"REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION('','',#{asm_rep},#{part_rep},#{idt})"
            )
            pds = W.add(f"PRODUCT_DEFINITION_SHAPE('','',#{asm_rep})")
            W.add(f"CONTEXT_DEPENDENT_SHAPE_REPRESENTATION(#{rr},#{pds})")
    W.add("ADVANCED_BREP_SHAPE_REPRESENTATION('',(),$)")
    open(path, "w", encoding="ascii").write(W.footer())
    return os.path.getsize(path)


def gen_holes(path):
    """200×100×10 带 1 个 Ø40 通孔的板。期望孔中心像素为背景色。"""
    W = Writer()
    W.header("holes")
    ctx = W.add("APPLICATION_CONTEXT('core data for automotive mechanical design processes')")
    W.add(f"APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#{ctx})")
    x0, y0, x1, y1, z0, z1 = 0.0, 0.0, 200.0, 100.0, 0.0, 10.0
    hx, hy, hr = 100.0, 50.0, 20.0
    top = [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    bot = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0)]
    faces = []
    # 上下面：外环 + 内圆
    for quad, z in ((top, z1), (bot, z0)):
        edges = [W.line(quad[k], quad[(k + 1) % 4]) for k in range(4)]
        outer = W.loop(edges)
        hole = W.circle_edge((hx, hy, z), (0, 0, -1 if z == z1 else 1), (1, 0, 0), hr, 0.0, 2 * math.pi)
        hole_loop = W.loop([hole])
        nz = (0, 0, 1) if z == z1 else (0, 0, -1)
        faces.append(W.face(outer, [hole_loop], W.plane(quad[0], nz, (1, 0, 0))))
    # 四周立面
    for k in range(4):
        a, b_ = top[k], top[(k + 1) % 4]
        a2, b2 = bot[k], bot[(k + 1) % 4]
        edges = [W.line(a, b_), W.line(b_, b2), W.line(b2, a2), W.line(a2, a)]
        lp = W.loop(edges)
        faces.append(W.face(lp, [], W.plane(a, (0, 0, 1), (1, 0, 0))))
    # 孔壁：一个整圆外环
    wall = W.circle_edge((hx, hy, z0), (0, 0, 1), (1, 0, 0), hr, 0.0, 2 * math.pi)
    faces.append(W.face(W.loop([wall]), [], W.plane((hx, hy, z0), (0, 0, 1), (1, 0, 0))))
    shell = W.add("CLOSED_SHELL('',(%s))" % ",".join("#%d" % f for f in faces))
    solid = W.add(f"MANIFOLD_SOLID_BREP('plate',#{shell})")
    W.add("SHAPE_REPRESENTATION('plate',(#%d),$)" % solid)
    open(path, "w", encoding="ascii").write(W.footer())
    return os.path.getsize(path)


def gen_box_stl(path, w=100.0, d=100.0, h=10.0):
    """闭合长方体（二进制 STL）：用于壁厚/边线/缓存测试。"""
    import struct
    x0, y0, z0 = 0.0, 0.0, 0.0
    x1, y1, z1 = w, d, h
    v = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
         (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    faces = [(0, 2, 1), (0, 3, 2), (4, 5, 6), (4, 6, 7),
             (0, 1, 5), (0, 5, 4), (1, 2, 6), (1, 6, 5),
             (2, 3, 7), (2, 7, 6), (3, 0, 4), (3, 4, 7)]
    out = bytearray(b"\0" * 80)
    out += struct.pack("<I", len(faces))
    for a, b, c in faces:
        out += struct.pack("<3f", 0, 0, 0)
        for k in (a, b, c):
            out += struct.pack("<3f", *v[k])
        out += struct.pack("<H", 0)
    open(path, "wb").write(bytes(out))
    return len(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures"))
    ap.add_argument("--faces", type=int, default=5300)
    ap.add_argument("--dense-only", action="store_true")
    args = ap.parse_args()
    os.makedirs(args.dir, exist_ok=True)
    n = gen_dense(os.path.join(args.dir, "dense.stp"), args.faces)
    print("dense.stp          %6.2f MB  (%d faces)" % (n / 1048576.0, args.faces))
    if args.dense_only:
        return
    print("assembly.stp       %6.2f KB" % (gen_assembly(os.path.join(args.dir, "assembly.stp"), "mapped") / 1024))
    print("assembly_cdsr.stp  %6.2f KB" % (gen_assembly(os.path.join(args.dir, "assembly_cdsr.stp"), "cdsr") / 1024))
    print("holes.stp          %6.2f KB" % (gen_holes(os.path.join(args.dir, "holes.stp")) / 1024))
    print("box.stl            %6.2f KB" % (gen_box_stl(os.path.join(args.dir, "box.stl")) / 1024))


if __name__ == "__main__":
    main()
