// Rasterize the original SVG paths; do not depend on external artwork.
const fs = require('fs');
const path = require('path');
const sharp = require(process.argv[2] || 'sharp');
const dir = path.join(__dirname, 'content/materials/particles/amphs_world_v2');
(async () => {
  for (const name of fs.readdirSync(dir).filter(file => file.endsWith('.svg')).map(file => path.basename(file, '.svg'))) {
    await sharp(path.join(dir, `${name}.svg`), { density: 288 })
      .resize(name === 'lightning' ? 512 : 128, name === 'lightning' ? 512 : 128).png().toFile(path.join(dir, `${name}.png`));
  }
})().catch(error => { console.error(error); process.exitCode = 1; });
