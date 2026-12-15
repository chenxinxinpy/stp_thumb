#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""用仓库里的 Python 参考实现（step_thumb.py）导出解析结果，供与 C++ 引擎逐行比对。

    python dump_parse.py <input.stp> <output.txt>

输出格式与 step_core 的 dumpParse 完全一致：每行 "<id> <KIND> <arg> <arg> ..."
  · None      -> *
  · Ref(n)    -> #n
  · float     -> %.17g
  · Enum .T.  -> .T.（不带引号）
  · string    -> 'text'（已反转义）
  · list      -> (a,b,c)

注意：Python 侧靠「以 . 开头」判定枚举，纯字符串若以 . 开头会判错——夹具里不存在这种值。
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
import step_thumb as st  # noqa: E402


def fmt(v):
    if v is None:
        return "*"
    if isinstance(v, st.Ref):
        return "#%d" % v.id
    if isinstance(v, list):
        return "(" + ",".join(fmt(x) for x in v) + ")"
    if isinstance(v, float):
        return "%.17g" % v
    if isinstance(v, str):
        return v if v.startswith(".") else "'%s'" % v
    return "'%s'" % v


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    text = open(sys.argv[1], "r", encoding="latin-1").read()
    ents = st.parse_entities(text)
    lines = []
    for eid in sorted(ents):
        kind, args = ents[eid][0], ents[eid][1]
        lines.append("%d %s %s" % (eid, kind, " ".join(fmt(a) for a in args)))
    out = "\n".join(lines) + ("\n" if lines else "")
    open(sys.argv[2], "w", encoding="utf-8", newline="\n").write(out)
    print("dump %d entities -> %s" % (len(ents), sys.argv[2]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
