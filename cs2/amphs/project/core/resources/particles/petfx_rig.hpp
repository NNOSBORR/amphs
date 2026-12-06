#pragma once
// Gerado por tools/petfx/generate.py --build. Nao editar.
// Rig dos pets 3D: ORDEM das pecas = tools/petfx/pets.py (indices usados em impl/pet_rig.cpp).
namespace resources::particles::petfx {
// peca: modelo, pai (-1 = raiz do pet), repouso no espaco do pai (pos + QAngle)
struct part_def { const char* name; const char* model; int parent; float pos[ 3 ]; float ang[ 3 ]; };
struct pet_def { const char* name; const part_def* parts; int count; float hover; };
inline constexpr part_def k_blobby_parts[] = {
    { "body", "models/amphs/pets/blobby/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_l", "models/amphs/pets/blobby/leg_l.vmdl", 0, { 0.400f, 3.600f, 3.900f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_r", "models/amphs/pets/blobby/leg_l.vmdl", 0, { 0.400f, -3.600f, 3.900f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/blobby/lid_l.vmdl", 0, { 7.460f, 2.281f, 8.682f }, { 4.000f, 17.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/blobby/lid_l.vmdl", 0, { 7.460f, -2.281f, 8.682f }, { 4.000f, -17.000f, 0.000f } },
};
inline constexpr part_def k_smiley_parts[] = {
    { "body", "models/amphs/pets/smiley/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/smiley/lid_l.vmdl", 0, { 8.367f, -1.932f, 11.141f }, { -14.000f, -13.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/smiley/lid_l.vmdl", 0, { 8.367f, 1.932f, 11.141f }, { -14.000f, 13.000f, 0.000f } },
};
inline constexpr part_def k_ghost_parts[] = {
    { "body", "models/amphs/pets/ghost/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_l", "models/amphs/pets/ghost/arm_l.vmdl", 0, { 0.500f, 6.400f, 9.500f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_r", "models/amphs/pets/ghost/arm_r.vmdl", 0, { 0.500f, -6.400f, 9.500f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_slime_parts[] = {
    { "body", "models/amphs/pets/slime/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "core", "models/amphs/pets/slime/core.vmdl", 0, { -1.000f, 0.000f, 3.600f }, { 0.000f, 0.000f, 0.000f } },
    { "bubble_0", "models/amphs/pets/slime/bubble_0.vmdl", 0, { -2.500f, 2.000f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "bubble_1", "models/amphs/pets/slime/bubble_1.vmdl", 0, { 1.500f, -3.000f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "bubble_2", "models/amphs/pets/slime/bubble_2.vmdl", 0, { -1.000f, -1.000f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/slime/lid_l.vmdl", 0, { 8.304f, 2.070f, 7.953f }, { -14.000f, 14.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/slime/lid_l.vmdl", 0, { 8.304f, -2.070f, 7.953f }, { -14.000f, -14.000f, 0.000f } },
};
inline constexpr part_def k_kitty_parts[] = {
    { "body", "models/amphs/pets/kitty/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "head", "models/amphs/pets/kitty/head.vmdl", 0, { 3.900f, 0.000f, 12.400f }, { 0.000f, 0.000f, 0.000f } },
    { "tail", "models/amphs/pets/kitty/tail.vmdl", 0, { -5.600f, 0.000f, 7.600f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_fl", "models/amphs/pets/kitty/leg_fl.vmdl", 0, { 2.200f, 2.100f, 4.000f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_fr", "models/amphs/pets/kitty/leg_fl.vmdl", 0, { 2.200f, -2.100f, 4.000f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_bl", "models/amphs/pets/kitty/leg_fl.vmdl", 0, { -4.200f, 2.100f, 4.000f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_br", "models/amphs/pets/kitty/leg_fl.vmdl", 0, { -4.200f, -2.100f, 4.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/kitty/lid_l.vmdl", 1, { 3.910f, 2.161f, 0.221f }, { -3.000f, 25.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/kitty/lid_l.vmdl", 1, { 3.910f, -2.161f, 0.221f }, { -3.000f, -25.000f, 0.000f } },
};
inline constexpr part_def k_bat_parts[] = {
    { "body", "models/amphs/pets/bat/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_l", "models/amphs/pets/bat/wing_l.vmdl", 0, { -0.800f, 3.900f, 0.800f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_r", "models/amphs/pets/bat/wing_r.vmdl", 0, { -0.800f, -3.900f, 0.800f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_l", "models/amphs/pets/bat/foot_l.vmdl", 0, { 0.000f, 1.500f, -4.300f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_r", "models/amphs/pets/bat/foot_l.vmdl", 0, { 0.000f, -1.500f, -4.300f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/bat/lid_l.vmdl", 0, { 4.131f, 1.605f, 0.472f }, { -6.000f, 20.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/bat/lid_l.vmdl", 0, { 4.131f, -1.605f, 0.472f }, { -6.000f, -20.000f, 0.000f } },
};
inline constexpr part_def k_fire_wisp_parts[] = {
    { "outer", "models/amphs/pets/fire_wisp/outer.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "mid", "models/amphs/pets/fire_wisp/mid.vmdl", 0, { 0.300f, 0.000f, 0.600f }, { 0.000f, 0.000f, 0.000f } },
    { "inner", "models/amphs/pets/fire_wisp/inner.vmdl", 0, { 0.600f, 0.000f, 1.000f }, { 0.000f, 0.000f, 0.000f } },
    { "face", "models/amphs/pets/fire_wisp/face.vmdl", 0, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "ember_0", "models/amphs/pets/fire_wisp/ember_0.vmdl", 0, { 0.000f, 0.000f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
    { "ember_1", "models/amphs/pets/fire_wisp/ember_0.vmdl", 0, { 0.000f, 0.000f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
    { "ember_2", "models/amphs/pets/fire_wisp/ember_0.vmdl", 0, { 0.000f, 0.000f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
    { "ember_3", "models/amphs/pets/fire_wisp/ember_0.vmdl", 0, { 0.000f, 0.000f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_heart_parts[] = {
    { "body", "models/amphs/pets/heart/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_star_parts[] = {
    { "body", "models/amphs/pets/star/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "face", "models/amphs/pets/star/face.vmdl", 0, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "spark_0", "models/amphs/pets/star/spark_0.vmdl", 0, { 0.000f, 0.000f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "spark_1", "models/amphs/pets/star/spark_0.vmdl", 0, { 0.000f, 0.000f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "spark_2", "models/amphs/pets/star/spark_0.vmdl", 0, { 0.000f, 0.000f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "spark_3", "models/amphs/pets/star/spark_0.vmdl", 0, { 0.000f, 0.000f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_ufo_parts[] = {
    { "saucer", "models/amphs/pets/ufo/saucer.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "dome", "models/amphs/pets/ufo/dome.vmdl", 0, { 0.000f, 0.000f, 1.400f }, { 0.000f, 0.000f, 0.000f } },
    { "alien", "models/amphs/pets/ufo/alien.vmdl", 0, { 0.000f, 0.000f, 2.600f }, { 0.000f, 0.000f, 0.000f } },
    { "beam", "models/amphs/pets/ufo/beam.vmdl", 0, { 0.000f, 0.000f, -1.800f }, { 0.000f, 0.000f, 0.000f } },
    { "light_0", "models/amphs/pets/ufo/light_0.vmdl", 0, { 9.700f, 0.000f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "light_1", "models/amphs/pets/ufo/light_0.vmdl", 0, { 4.850f, 8.400f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "light_2", "models/amphs/pets/ufo/light_0.vmdl", 0, { -4.850f, 8.400f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "light_3", "models/amphs/pets/ufo/light_0.vmdl", 0, { -9.700f, 0.000f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "light_4", "models/amphs/pets/ufo/light_0.vmdl", 0, { -4.850f, -8.400f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "light_5", "models/amphs/pets/ufo/light_0.vmdl", 0, { 4.850f, -8.400f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_frog_parts[] = {
    { "body", "models/amphs/pets/frog/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "eye_l", "models/amphs/pets/frog/eye_l.vmdl", 0, { 3.500f, 3.400f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "eye_r", "models/amphs/pets/frog/eye_l.vmdl", 0, { 3.500f, -3.400f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/frog/lid_l.vmdl", 0, { 3.500f, 3.400f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/frog/lid_l.vmdl", 0, { 3.500f, -3.400f, 10.000f }, { 0.000f, 0.000f, 0.000f } },
    { "back_l", "models/amphs/pets/frog/back_l.vmdl", 0, { -4.200f, 5.200f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "back_r", "models/amphs/pets/frog/back_l.vmdl", 0, { -4.200f, -5.200f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "front_l", "models/amphs/pets/frog/front_l.vmdl", 0, { 4.200f, 4.000f, 2.600f }, { 0.000f, 0.000f, 0.000f } },
    { "front_r", "models/amphs/pets/frog/front_l.vmdl", 0, { 4.200f, -4.000f, 2.600f }, { 0.000f, 0.000f, 0.000f } },
    { "tongue", "models/amphs/pets/frog/tongue.vmdl", 0, { 1.000f, 0.000f, 4.400f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr part_def k_bunny_parts[] = {
    { "body", "models/amphs/pets/bunny/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "head", "models/amphs/pets/bunny/head.vmdl", 0, { 2.600f, 0.000f, 13.600f }, { 0.000f, 0.000f, 0.000f } },
    { "ear_l", "models/amphs/pets/bunny/ear_l.vmdl", 1, { -0.400f, 2.100f, 3.400f }, { 0.000f, 0.000f, -10.000f } },
    { "ear_r", "models/amphs/pets/bunny/ear_l.vmdl", 1, { -0.400f, -2.100f, 3.400f }, { 0.000f, 0.000f, 10.000f } },
    { "foot_l", "models/amphs/pets/bunny/foot_l.vmdl", 0, { 1.200f, 2.600f, 1.400f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_r", "models/amphs/pets/bunny/foot_l.vmdl", 0, { 1.200f, -2.600f, 1.400f }, { 0.000f, 0.000f, 0.000f } },
    { "paw_l", "models/amphs/pets/bunny/paw_l.vmdl", 0, { 3.800f, 2.100f, 7.000f }, { 0.000f, 0.000f, 0.000f } },
    { "paw_r", "models/amphs/pets/bunny/paw_l.vmdl", 0, { 3.800f, -2.100f, 7.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/bunny/lid_l.vmdl", 1, { 4.064f, 1.982f, 0.316f }, { -4.000f, 26.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/bunny/lid_l.vmdl", 1, { 4.064f, -1.982f, 0.316f }, { -4.000f, -26.000f, 0.000f } },
};
inline constexpr part_def k_penguin_parts[] = {
    { "body", "models/amphs/pets/penguin/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "flip_l", "models/amphs/pets/penguin/flip_l.vmdl", 0, { 0.200f, 6.300f, 10.000f }, { 0.000f, 0.000f, 14.000f } },
    { "flip_r", "models/amphs/pets/penguin/flip_l.vmdl", 0, { 0.200f, -6.300f, 10.000f }, { 0.000f, 0.000f, -14.000f } },
    { "foot_l", "models/amphs/pets/penguin/foot_l.vmdl", 0, { 1.400f, 2.400f, 0.500f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_r", "models/amphs/pets/penguin/foot_l.vmdl", 0, { 1.400f, -2.400f, 0.500f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/penguin/lid_l.vmdl", 0, { 5.955f, 1.773f, 11.401f }, { -4.000f, 18.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/penguin/lid_l.vmdl", 0, { 5.955f, -1.773f, 11.401f }, { -4.000f, -18.000f, 0.000f } },
};
inline constexpr part_def k_panda_parts[] = {
    { "body", "models/amphs/pets/panda/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "head", "models/amphs/pets/panda/head.vmdl", 0, { 1.800f, 0.000f, 15.200f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_l", "models/amphs/pets/panda/arm_l.vmdl", 0, { 1.400f, 4.800f, 9.600f }, { 0.000f, 0.000f, 12.000f } },
    { "arm_r", "models/amphs/pets/panda/arm_l.vmdl", 0, { 1.400f, -4.800f, 9.600f }, { 0.000f, 0.000f, -12.000f } },
    { "leg_l", "models/amphs/pets/panda/leg_l.vmdl", 0, { 0.800f, 3.200f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "leg_r", "models/amphs/pets/panda/leg_l.vmdl", 0, { 0.800f, -3.200f, 3.000f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/panda/lid_l.vmdl", 1, { 4.576f, 1.943f, 0.174f }, { -2.000f, 23.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/panda/lid_l.vmdl", 1, { 4.576f, -1.943f, 0.174f }, { -2.000f, -23.000f, 0.000f } },
};
inline constexpr part_def k_duck_parts[] = {
    { "body", "models/amphs/pets/duck/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_l", "models/amphs/pets/duck/wing_l.vmdl", 0, { -0.800f, 5.400f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_r", "models/amphs/pets/duck/wing_l.vmdl", 0, { -0.800f, -5.400f, 8.000f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_l", "models/amphs/pets/duck/foot_l.vmdl", 0, { 0.600f, 2.200f, 1.300f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_r", "models/amphs/pets/duck/foot_l.vmdl", 0, { 0.600f, -2.200f, 1.300f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/duck/lid_l.vmdl", 0, { 7.087f, 2.352f, 13.494f }, { -12.000f, 34.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/duck/lid_l.vmdl", 0, { 7.087f, -2.352f, 13.494f }, { -12.000f, -34.000f, 0.000f } },
};
inline constexpr part_def k_octopus_parts[] = {
    { "head", "models/amphs/pets/octopus/head.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_0", "models/amphs/pets/octopus/arm_0.vmdl", 0, { 3.118f, 1.800f, -4.400f }, { 0.000f, 30.000f, 0.000f } },
    { "arm_1", "models/amphs/pets/octopus/arm_0.vmdl", 0, { 0.000f, 3.600f, -4.400f }, { 0.000f, 90.000f, 0.000f } },
    { "arm_2", "models/amphs/pets/octopus/arm_0.vmdl", 0, { -3.118f, 1.800f, -4.400f }, { 0.000f, 150.000f, 0.000f } },
    { "arm_3", "models/amphs/pets/octopus/arm_0.vmdl", 0, { -3.118f, -1.800f, -4.400f }, { 0.000f, 210.000f, 0.000f } },
    { "arm_4", "models/amphs/pets/octopus/arm_0.vmdl", 0, { -0.000f, -3.600f, -4.400f }, { 0.000f, 270.000f, 0.000f } },
    { "arm_5", "models/amphs/pets/octopus/arm_0.vmdl", 0, { 3.118f, -1.800f, -4.400f }, { 0.000f, 330.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/octopus/lid_l.vmdl", 0, { 5.570f, 1.918f, -0.619f }, { 6.000f, 19.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/octopus/lid_l.vmdl", 0, { 5.570f, -1.918f, -0.619f }, { 6.000f, -19.000f, 0.000f } },
};
inline constexpr part_def k_bee_parts[] = {
    { "body", "models/amphs/pets/bee/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_l", "models/amphs/pets/bee/wing_l.vmdl", 0, { -1.400f, 2.400f, 3.800f }, { 0.000f, 0.000f, 0.000f } },
    { "wing_r", "models/amphs/pets/bee/wing_r.vmdl", 0, { -1.400f, -2.400f, 3.800f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/bee/lid_l.vmdl", 0, { 6.897f, 1.705f, 1.672f }, { -4.000f, 26.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/bee/lid_l.vmdl", 0, { 6.897f, -1.705f, 1.672f }, { -4.000f, -26.000f, 0.000f } },
};
inline constexpr part_def k_mushroom_parts[] = {
    { "stem", "models/amphs/pets/mushroom/stem.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "cap", "models/amphs/pets/mushroom/cap.vmdl", 0, { 0.000f, 0.000f, 8.600f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_l", "models/amphs/pets/mushroom/foot_l.vmdl", 0, { 0.600f, 2.000f, 0.600f }, { 0.000f, 0.000f, 0.000f } },
    { "foot_r", "models/amphs/pets/mushroom/foot_l.vmdl", 0, { 0.600f, -2.000f, 0.600f }, { 0.000f, 0.000f, 0.000f } },
    { "lid_l", "models/amphs/pets/mushroom/lid_l.vmdl", 0, { 3.671f, 1.483f, 5.368f }, { -10.000f, 22.000f, 0.000f } },
    { "lid_r", "models/amphs/pets/mushroom/lid_l.vmdl", 0, { 3.671f, -1.483f, 5.368f }, { -10.000f, -22.000f, 0.000f } },
};
inline constexpr part_def k_robot_parts[] = {
    { "body", "models/amphs/pets/robot/body.vmdl", -1, { 0.000f, 0.000f, 0.000f }, { 0.000f, 0.000f, 0.000f } },
    { "head", "models/amphs/pets/robot/head.vmdl", 0, { 0.000f, 0.000f, 15.000f }, { 0.000f, 0.000f, 0.000f } },
    { "eyes", "models/amphs/pets/robot/eyes.vmdl", 1, { 4.850f, 0.000f, 0.400f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_l", "models/amphs/pets/robot/arm_l.vmdl", 0, { 0.000f, 5.400f, 8.600f }, { 0.000f, 0.000f, 0.000f } },
    { "arm_r", "models/amphs/pets/robot/arm_l.vmdl", 0, { 0.000f, -5.400f, 8.600f }, { 0.000f, 0.000f, 0.000f } },
    { "wheel", "models/amphs/pets/robot/wheel.vmdl", 0, { 0.000f, 0.000f, 2.400f }, { 0.000f, 0.000f, 0.000f } },
};
inline constexpr pet_def k_pets[] = {
    { "blobby", k_blobby_parts, 5, 0.000f },
    { "smiley", k_smiley_parts, 3, 0.000f },
    { "ghost", k_ghost_parts, 3, 3.000f },
    { "slime", k_slime_parts, 7, 0.000f },
    { "kitty", k_kitty_parts, 9, 0.000f },
    { "bat", k_bat_parts, 7, 22.000f },
    { "fire wisp", k_fire_wisp_parts, 8, 3.000f },
    { "heart", k_heart_parts, 1, 6.000f },
    { "star", k_star_parts, 6, 6.000f },
    { "ufo", k_ufo_parts, 10, 22.000f },
    { "frog", k_frog_parts, 10, 0.000f },
    { "bunny", k_bunny_parts, 10, 0.000f },
    { "penguin", k_penguin_parts, 7, 0.000f },
    { "panda", k_panda_parts, 8, 0.000f },
    { "duck", k_duck_parts, 7, 0.000f },
    { "octopus", k_octopus_parts, 9, 9.000f },
    { "bee", k_bee_parts, 5, 18.000f },
    { "mushroom", k_mushroom_parts, 6, 0.000f },
    { "robot", k_robot_parts, 6, 0.000f },
};

// monstrinhos (Quaternius CC0): modelo com esqueleto; anims = sequencias que existem, separadas por virgula
#define PETFX_HAS_MONSTERS 0
struct monster_def { const char* name; const char* model; bool flying; const char* anims; };
}
