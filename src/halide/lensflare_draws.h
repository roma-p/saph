// The Lens Flare's rays: each line's random turn and length as the reference draws them,
// measured from its renders (batches rays_*, ~/millsaph_measure/rays). Line k's draw for the
// seed s' = floor(rand_seed) mod 2^20 is u = frac(c + a s') (exact over seeds 0 .. 10^9 and
// negative ones, 20 to 60 seeds a line; 0 and 0.48 the same seed); a and c here as 32-bit
// fixed point, u = ((c + a s') mod 2^32) / 2^32 in integers. The turn: jitter_angles x (u - 0.5)
// x the lines' spacing; the length: min + (max - min) u of radius_range. The same draws
// whatever ray_number (line k the k-th), turns and lengths independent. Constants of lines
// 0-2 from 2-6 rays (the widest spacing), 3-15 from 32, 16-63 from 130; within ~0.5 deg on
// 1-3 lines, 0.03 of the spacing beyond, lengths within ~0.01.
#ifndef MILLSAPH_LENSFLARE_DRAWS_H
#define MILLSAPH_LENSFLARE_DRAWS_H

#include <stdint.h>

#include "glare_layout.h" // (LENS_DRAW_SEEDS)

#define LENS_DRAW_LINES 64

// per line: the turn's a, c, the length's a, c
static const uint32_t lens_ray_draws[LENS_DRAW_LINES][4] = {
    {0x0177f268u, 0x359b3d08u, 0x7f26559fu, 0xca12d773u}, // 0
    {0x655a062bu, 0x222c6690u, 0xa061c8eeu, 0xd59945b7u}, // 1
    {0x1c8c628du, 0x956c0d6fu, 0xc6289854u, 0x4c2dc3b1u}, // 2
    {0x89852f46u, 0xfd3e5accu, 0x52f0eba8u, 0xce2ec01eu}, // 3
    {0x0eba92fau, 0x25243aaau, 0xa930ea2bu, 0x703aa297u}, // 4
    {0x0ea2b5e8u, 0x6063da7fu, 0x2b5ebb41u, 0xbd3752d4u}, // 5
    {0xebb3bf40u, 0x833a79acu, 0x3bf08641u, 0xb6dd0570u}, // 6
    {0x0863d5bfu, 0xadc6a1e1u, 0x3d5c7290u, 0xd58132ebu}, // 7
    {0xc729217fu, 0xa595e34bu, 0x9218a791u, 0x067215f2u}, // 8
    {0x8a79c99du, 0xa18ac3b1u, 0x9c9b4cbeu, 0xacba5a92u}, // 9
    {0xb4cbf5ccu, 0x2b6b2e4eu, 0xbf5a8962u, 0xa3e1d5fau}, // 10
    {0xa895ccc1u, 0x624c8bd0u, 0x5ccc84e1u, 0x3bc763fcu}, // 11
    {0xc84d768cu, 0xc7bace7du, 0xd767668au, 0x3aeab9e7u}, // 12
    {0x766919ddu, 0x6da76e7du, 0x91a155edu, 0xdd02961bu}, // 13
    {0x155ee127u, 0xc8d45db5u, 0xedf07a49u, 0xd626cc54u}, // 14
    {0x07a4ed14u, 0xb869aecbu, 0x4ecafbc1u, 0x4e4fc733u}, // 15
    {0xafb16a3bu, 0xa36e6258u, 0x16a6ffa9u, 0xe4ef0563u}, // 16
    {0x6ffa7f69u, 0x69a26544u, 0xa7faaf61u, 0xaf53e137u}, // 17
    {0xaaf65366u, 0x5a835061u, 0x653c31b3u, 0x383b64c4u}, // 18
    {0xc31b0f9cu, 0x39959639u, 0xb0e1ade9u, 0x81bd14c3u}, // 19
    {0x1aded6dbu, 0x490bc7b5u, 0xed614b85u, 0x035c0e13u}, // 20
    {0x14b7d2e7u, 0x384cc466u, 0x7d3131b7u, 0xab931c31u}, // 21
    {0x131c2e0cu, 0x2fbaf6bdu, 0xc2c7881eu, 0xdcdbc81bu}, // 22
    {0x78820a9cu, 0xd0933196u, 0x209a75f3u, 0x726dbb36u}, // 23
    {0xa75f91b2u, 0x2ed92a9au, 0xf92022b3u, 0xbc8f974fu}, // 24
    {0x022aeca6u, 0xd4ee45d5u, 0xaeceb555u, 0x81519f05u}, // 25
    {0xeb5a417du, 0xc5673cbfu, 0xa41c563fu, 0xfcd4b2cau}, // 26
    {0xc570d355u, 0x76ae79a6u, 0x3b7f2bc5u, 0xe34aa559u}, // 27
    {0xf2bd77e5u, 0xd9ca22c1u, 0xd76d5de0u, 0x5c07c28eu}, // 28
    {0xd5dda6a5u, 0x52441d02u, 0xda5d13a6u, 0x07403c8fu}, // 29
    {0xd13a6be4u, 0xb9712febu, 0xa6c4749au, 0xf9b6c542u}, // 30
    {0x4749f199u, 0x618d3f46u, 0x9f19a82au, 0xbecb9dfdu}, // 31
    {0x9a825d25u, 0x086fffadu, 0x25d2d59cu, 0x582a84bfu}, // 32
    {0x2d59d6a6u, 0xf0839e28u, 0x9d662479u, 0x3d5d0ce0u}, // 33
    {0x62468496u, 0xcc2f266eu, 0x6849bbeau, 0x5bcf0528u}, // 34
    {0x9bbe8ef3u, 0xc8f63ec0u, 0xe8f3c387u, 0x1879725bu}, // 35
    {0x3c381da2u, 0x7ff24aeau, 0x81da6297u, 0x4c3b0d07u}, // 36
    {0xa6295738u, 0x066b1fa3u, 0x9573c081u, 0x488746c0u}, // 37
    {0x3c08635bu, 0xe90b8ae7u, 0x863604b3u, 0xd2e75d54u}, // 38
    {0x604b6977u, 0x2984a7b5u, 0xb6975688u, 0x285388fcu}, // 39
    {0x756890e3u, 0x3fcee114u, 0x890ddd5cu, 0xfbcffc88u}, // 40
    {0xddd600f1u, 0x1a4db8f4u, 0x600fc09du, 0x75e69263u}, // 41
    {0xfc09e050u, 0x1b70b582u, 0x9e1327a6u, 0x35fb45d0u}, // 42
    {0x327a58a3u, 0x205e1aacu, 0xa58e39d8u, 0x5074562cu}, // 43
    {0xe39d902au, 0x74aa9389u, 0xd8f71eedu, 0x51aca3abu}, // 44
    {0x71e9ad27u, 0xe0615134u, 0x9ac3fd4cu, 0x3a689a9bu}, // 45
    {0x3fd4d796u, 0xa2ff98bbu, 0x4d6afd51u, 0x82c18d68u}, // 46
    {0xafd534fcu, 0x6c2dc89au, 0x5362460eu, 0x1882470cu}, // 47
    {0x2460f1ddu, 0x66d6e8b1u, 0x0f1ffee3u, 0x5f93eb49u}, // 48
    {0xffee3188u, 0x311d7205u, 0xe31a4f28u, 0x325540bbu}, // 49
    {0xa4f31c2bu, 0xdfdf8782u, 0x31c75e74u, 0xe064f812u}, // 50
    {0x75e5d98au, 0xfe7bb06cu, 0x5d9d5446u, 0x304d93b4u}, // 51
    {0xd53ddfffu, 0x8cabcfa6u, 0xc91256dbu, 0x5faf7b52u}, // 52
    {0x256d695eu, 0x09608826u, 0xd69c8ee5u, 0x206d15afu}, // 53
    {0xc8ee8aeau, 0x583d58e5u, 0xe8b2235fu, 0x9b713f1fu}, // 54
    {0x22361babu, 0xdfc08a94u, 0x61c93b9fu, 0x6fc8e0fcu}, // 55
    {0x93ba4559u, 0x85040990u, 0xa457ff0fu, 0xb3111385u}, // 56
    {0x7ff12cd4u, 0x8e2bd8fdu, 0x12d4954fu, 0xf01aa35fu}, // 57
    {0x4950fafbu, 0xbf5863e8u, 0x0fb52504u, 0x289d082eu}, // 58
    {0x524fd6bdu, 0x598a2b3eu, 0xfd6fd63du, 0xd46c49d2u}, // 59
    {0xfd63e705u, 0x143ae47du, 0x3e7ad034u, 0xe0d91981u}, // 60
    {0xad03763fu, 0x090a3cecu, 0x354c3a41u, 0xb2ca27cfu}, // 61
    {0xc3a44566u, 0xea260ba8u, 0x445a3be1u, 0x239ddf07u}, // 62
    {0xa3bce1b2u, 0xc98ae2abu, 0xce1afc34u, 0x842da356u}, // 63
};

#endif
