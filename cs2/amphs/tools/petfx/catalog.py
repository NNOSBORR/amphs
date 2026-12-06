"""Lista final dos pets proprios (ordem = indice salvo na config; depois do lancamento so APPEND).
Chick saiu a pedido em 10-18 (antes de lancar).
Os que ganharam modelagem organica (sdfpets) substituem a versao antiga no MESMO indice."""
import pets
import sdfpets

PETS = [pets.blobby, pets.smiley, pets.ghost, pets.slime, sdfpets.kitty, pets.bat, pets.wisp, pets.heart, pets.star,
        pets.ufo, sdfpets.frog, sdfpets.bunny, sdfpets.penguin, sdfpets.panda, sdfpets.duck,
        sdfpets.octopus, sdfpets.bee, pets.mushroom, pets.robot]
PALETTES = pets.PALETTES
