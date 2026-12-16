"""Convert the existing brand icon to a small, opaque firmware asset. No redesign."""
from pathlib import Path
import struct, sys
from PIL import Image

root=Path(__file__).resolve().parents[1]
source=Image.open(root/'assets/branding/okboard-256.png').convert('RGBA')
source=source.resize((112,112),Image.Resampling.LANCZOS)
black=Image.new('RGBA',source.size,(0,0,0,255))
black.alpha_composite(source)
data=b''.join(struct.pack('<H',((r>>3)<<11)|((g>>2)<<5)|(b>>3))
              for r,g,b in black.convert('RGB').getdata())
output=root/'assets/branding/boot-logo.rgb565'
if '--check' in sys.argv:
    assert output.read_bytes()==data,'Boot logo does not match the existing brand asset'
else:
    output.write_bytes(data)
print('PASS boot logo: existing brand, 112x112 RGB565, 25088 bytes')
