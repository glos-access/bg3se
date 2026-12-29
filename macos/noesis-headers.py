# Fits the interface library's headers (the archive pull-externals.bat loads) to the Mac:
#   noesis-headers.py <sdk>/Include
# The archive was arranged for Microsoft's compiler, which puts overloaded virtual functions into the
# table in reverse order. Clang keeps the order they are declared in, so the two readers of a property
# go back to the library's own order, and the renamed one gets the name the game exports.
import os, sys
folder = os.path.join(sys.argv[1], "NsCore")
def change(name, pairs):
    path = os.path.join(folder, name)
    text = before = open(path, encoding="utf-8", newline="").read()
    for old, new in pairs:
        old, new = (x.replace("\n", "\r\n") if "\r\n" in text else x for x in (old, new))
        if new in text: continue
        if text.count(old) != 1: raise SystemExit(f"{name}: {text.count(old)} places for {old[:60]!r}")
        text = text.replace(old, new)
    # A header that fits already keeps its date, or the next build would compile everything that includes it.
    if text != before: open(path, "w", encoding="utf-8", newline="").write(text)
change("TypeProperty.h", [('''    /// Copies the value of the pointer to the given address
    virtual void GetCopy(const void* ptr, void* dest) const;

    /// Gets a pointer to the value of the property
    virtual const void* Get(const void* ptr) const;
''', '''    /// Gets a pointer to the value of the property
    virtual const void* Get(const void* ptr) const;

    /// Copies the value of the pointer to the given address
    virtual void GetCopy(const void* ptr, void* dest) const __asm__("__ZNK6Noesis12TypeProperty3GetEPKvPv");
''')])
change("TypePropertyImpl.h", [("    void Get(const void* ptr, void* dest) const override;", "    void Get(const void* ptr, void* dest) const;")])
print("headers fit")
