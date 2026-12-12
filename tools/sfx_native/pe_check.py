import struct
import sys

p = sys.argv[1] if len(sys.argv) > 1 else r"D:\Project\SlexionTools\dist\SlexionTools_0.3.0_x64_Setup.exe"
d = open(p, "rb").read()
print("file size", len(d))

e_lfanew = struct.unpack("<I", d[0x3C:0x40])[0]
assert d[e_lfanew:e_lfanew + 4] == b"PE\0\0"
nsec = struct.unpack("<H", d[e_lfanew + 6:e_lfanew + 8])[0]
opt_size = struct.unpack("<H", d[e_lfanew + 20:e_lfanew + 22])[0]
opt = e_lfanew + 24
magic = struct.unpack("<H", d[opt:opt + 2])[0]
print("PE32+" if magic == 0x20B else "PE32", "sections", nsec)

sec = opt + opt_size
end = 0
for i in range(nsec):
    o = sec + i * 40
    name = d[o:o + 8].rstrip(b"\0").decode("ascii", "replace")
    vsize, vaddr, rawsize, rawptr = struct.unpack("<IIII", d[o + 8:o + 24])
    print("  %-10s vaddr=%08x vsize=%8d rawptr=%8d rawsize=%8d" % (name, vaddr, vsize, rawptr, rawsize))
    end = max(end, rawptr + rawsize)

print("最后一节结束于", end, " 文件大小", len(d), " 覆盖层(overlay)", len(d) - end)
