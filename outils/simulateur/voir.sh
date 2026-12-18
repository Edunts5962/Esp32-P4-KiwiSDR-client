#!/bin/sh
# lance le simulateur et convertit les captures en PNG dans /tmp/simimg
rm -rf /tmp/simimg && mkdir -p /tmp/simimg && ./sim /tmp/simimg > /tmp/sim.log 2>&1
python3 -c "
import glob
from PIL import Image
for f in glob.glob('/tmp/simimg/*.ppm'):
    if 'anim' in f: continue
    Image.open(f).save(f[:-4]+'.png')
"
