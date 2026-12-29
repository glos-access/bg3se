# The built-in Lua files as one block, in the format LuaBundle::LoadBuffer reads
# (what ResourceBundler.exe makes on Windows): bundle.py <LuaScripts> <output>
import os, struct, sys
root, out = sys.argv[1:3]
with open(out, "wb") as f:
    for folder, _, names in sorted(os.walk(root)):
        for name in sorted(names):
            path = os.path.join(folder, name)
            key = os.path.relpath(path, root).replace(os.sep, "/").encode()
            body = open(path, "rb").read()
            f.write(struct.pack("<II", len(key), len(body)) + key + body)
