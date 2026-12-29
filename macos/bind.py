#!/usr/bin/env python3
# Bindings.inl from bindings.txt: bind.py <look.py of BG3Access> ; needs the index look.py makes.
# --names writes nothing and only says which names are missing or stand for several addresses.
import importlib.util, os, sys
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("look", sys.argv[1]); look = importlib.util.module_from_spec(spec); spec.loader.exec_module(look)
program = look.Program()
squeeze = lambda s: "".join(s.split())
names = {}
for n in program.names: names.setdefault(squeeze(n[3]), []).append(n)
out, missing = [], 0
for line in open(os.path.join(here, "bindings.txt")):
    line = line.strip()
    if not line or line.startswith("#"): continue
    field, name = (x.strip() for x in line.split("|", 1))
    kind = "BIND"
    if field.startswith("call "): kind, field = "CALL", field[5:].strip()
    # a name that starts with an underscore is given as it stands in the symbol table
    # and three dots stand for any part of a long one
    if "..." in name:
        first, *middle, last = (squeeze(part) for part in name.split("..."))
        hits = [n for key, same in names.items() if key.startswith(first) and key.endswith(last) and all(m in key for m in middle) for n in same]
    else: hits = [n for n in program.names if n[2] == name] if name.startswith("_") else names.get(squeeze(name), [])
    if len({h[0] for h in hits}) != 1:
        print(f"{'MISSING' if not hits else 'SEVERAL'} {field}: {name}", *(f"{h[0]:#x} {h[2]}" for h in hits))
        missing += not hits
        continue
    out.append(f'{kind}({field}, "{hits[0][2]}")\n')
if "--names" not in sys.argv:
    open(os.path.join(here, "Bindings.inl"), "w").write("// Made by bind.py from bindings.txt.\n" + "".join(out))
print(len(out), "bound,", missing, "missing")
