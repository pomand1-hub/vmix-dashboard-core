# Synthetic slides with embedded raster images, vector elements and text.
from pathlib import Path
import zlib,random
N=36
objects=[b'<< /Type /Catalog /Pages 2 0 R >>',b'',b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>']
def stream(info,body):
    data=zlib.compress(body,2)
    return f'<< {info} /Filter /FlateDecode /Length {len(data)} >>\nstream\n'.encode()+data+b'\nendstream'
kids=[]
for p in range(N):
    rng=random.Random(p)
    pix=bytearray()
    for y in range(90):
        row=b''.join(bytes([rng.randrange(256),y*2,20+p*5])*10 for x in range(160))
        pix.extend(row*10)
    objects.append(stream('/Type /XObject /Subtype /Image /Width 1600 /Height 900 /ColorSpace /DeviceRGB /BitsPerComponent 8',bytes(pix)))
    image=len(objects)
    ops=f'q 460 0 0 259 475 155 cm /I Do Q\nBT /F 28 Tf 32 470 Td (Presentation {p+1}) Tj ET\n'
    for i in range(120):
        ops+=f'0.1 0.5 0.7 rg {32+i*3.5} 72 2 {rng.randrange(320)} re f\n'
    objects.append(stream('',ops.encode()))
    objects.append(f'<< /Type /Page /Parent 2 0 R /Resources << /XObject << /I {image} 0 R >> /Font << /F 3 0 R >> >> /MediaBox [0 0 960 540] /Contents {image+1} 0 R >>'.encode())
    kids.append(f'{len(objects)} 0 R')
objects[1]=f'<< /Type /Pages /Count {N} /Kids [{" ".join(kids)}] >>'.encode()
out=bytearray(b'%PDF-1.4\n')
xref=['0000000000 65535 f \n']
for n,b in enumerate(objects,1):
    xref.append(f'{len(out):010} 00000 n \n')
    out+=f'{n} 0 obj\n'.encode()+b+b'\nendobj\n'
pos=len(out)
out+=(f'xref\n0 {len(xref)}\n'+''.join(xref)+f'trailer\n<< /Size {len(xref)} /Root 1 0 R >>\nstartxref\n{pos}\n%%EOF\n').encode()
Path('bench.pdf').write_bytes(out)
print('BENCH pdf bytes',len(out))
