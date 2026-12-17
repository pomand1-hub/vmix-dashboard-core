# Generate three solid-colour PDF pages with known pixels, no extra packages.
from pathlib import Path
objects = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Count 3 /Kids [3 0 R 5 0 R 7 0 R] >>"]
for w,h,rgb in [(960,540,"1 0 0"),(480,720,"0 1 0"),(960,540,"0 0 1")]:
    stream = f"{rgb} rg 0 0 {w} {h} re f\n"
    objects.extend([f"<< /Type /Page /Parent 2 0 R /Resources << >> /MediaBox [0 0 {w} {h}] /Contents {len(objects)+2} 0 R >>",
                    f"<< /Length {len(stream)} >>\nstream\n{stream}endstream"])
data = "%PDF-1.4\n"
xref = ["0000000000 65535 f \n"]
for i,obj in enumerate(objects,1):
    xref.append(f"{len(data):010} 00000 n \n")
    data += f"{i} 0 obj\n{obj}\nendobj\n"
pos = len(data)
data += f"xref\n0 {len(xref)}\n" + "".join(xref)
data += f"trailer\n<< /Size {len(xref)} /Root 1 0 R >>\nstartxref\n{pos}\n%%EOF\n"
Path("test.pdf").write_bytes(data.encode("ascii"))
