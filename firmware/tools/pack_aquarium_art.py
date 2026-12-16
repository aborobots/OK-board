"""Compile a project-owned background into a decoder-free RGB565 flash asset."""
from pathlib import Path
from PIL import Image
root=Path(__file__).resolve().parents[1]
im=Image.open(root/'assets/aquarium/aquarium-background-v1.png').convert('RGB').resize((560,170),Image.Resampling.LANCZOS)
values=[((r>>3)<<11)|((g>>2)<<5)|(b>>3) for r,g,b in im.getdata()]
rows=['/* Generated from assets/aquarium/aquarium-background-v1.png. */','#pragma once','#include <stdint.h>','static const uint16_t wb_aquarium_background[560*170]={']
rows += [','.join(hex(v) for v in values[i:i+24])+',' for i in range(0,len(values),24)]
rows += ['};']
(root/'main/wb_aquarium_background.h').write_text('\n'.join(rows)+'\n',encoding='utf8')
print('RGB565 background:',len(values)*2,'bytes; no runtime decoder or additional framebuffer')
atlas=Image.open(root/'assets/aquarium/fish-atlas-v1.png').convert('RGBA')
sprites=[]
for row in range(3):
    for col in range(2):
        cell=atlas.crop((col*atlas.width//2,row*atlas.height//3,(col+1)*atlas.width//2,(row+1)*atlas.height//3))
        bbox=cell.getchannel('A').point(lambda a:255 if a>32 else 0).getbbox()
        assert bbox
        sprite=cell.crop(bbox);sprite.thumbnail((92,52),Image.Resampling.LANCZOS)
        tile=Image.new('RGBA',(96,56));tile.paste(sprite,((96-sprite.width)//2,(56-sprite.height)//2))
        sprites.append(tile)
colors=[];alpha=[]
for tile in sprites:
    for r,g,b,a in tile.getdata():
        colors.append(((r>>3)<<11)|((g>>2)<<5)|(b>>3));alpha.append((a*15+127)//255)
rows=['/* Generated from assets/aquarium/fish-atlas-v1.png; original alpha preserved. */','#pragma once','#include <stdint.h>','static const uint16_t wb_fish_colors[6*96*56]={']
rows += [','.join(hex(v) for v in colors[i:i+24])+',' for i in range(0,len(colors),24)]
rows += ['};','static const uint8_t wb_fish_alpha[6*96*56/2]={']
packed=[alpha[i]|(alpha[i+1]<<4) for i in range(0,len(alpha),2)]
rows += [','.join(str(v) for v in packed[i:i+32])+',' for i in range(0,len(packed),32)]
rows += ['};']
(root/'main/wb_aquarium_sprites.h').write_text('\n'.join(rows)+'\n',encoding='utf8')
print('6 fish sprites: RGB565 + 4-bit alpha,',len(colors)*2+len(packed),'bytes')
