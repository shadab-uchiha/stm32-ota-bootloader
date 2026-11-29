import struct,zlib,sys
app=open(sys.argv[1],'rb').read()
f=[0xB00710AD,0,len(app),zlib.crc32(app)&0xFFFFFFFF,2,0,0,0xFF,0]
meta=struct.pack('<9I',*f)
open('meta.bin','wb').write(meta+struct.pack('<I',zlib.crc32(meta)&0xFFFFFFFF))
print("meta.bin written")