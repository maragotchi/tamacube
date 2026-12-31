// A small saved Tamagotchi for each game, for the other Tamagotchi when the game file on the card has none in it (the board keeps your saves to itself, so a
// file straight from a dump never gets one) or one that cannot link, such as an egg. Its character and name are set in partner.js, as for one from the card.
// Each is the game's own 4 KB save page: hex bytes, 00*6 for six times 00, the rest erased (FF).
import { GAME_PLUS_COLOR, GAME_ID_L, GAME_PS } from "./partner.js";

const PLUS_COLOR = `
  01000100020e00000304 00*6 0200000032 00*6 0501 00*11 4963010100000100070700c0 00*5 0100000005 00*6 026c016c6c6c0005010c03 00*13
  ff0923116c016c6c6c02 00*490
`;

const ID_L = `
  01040300030c000000020c 00*5 04 00*10 0501ffff 00*11 602401010405 00*27 010000110a 00*8 166c6ce06c6c0002010c05 00*705
`;

// (the second half of the P's is not a copy of the first: with two the same it asks for new batteries)
const PS = `
  0a00060006000000150000090409000502000000fb070000c84501000000 023a0300ffffffff00020002 00*8 fb211e0b0365000000005015000054555501005455555554
  00*7 010000000b01010101000000000d 6c*5 000a1c0c 00*8 04 00*13 04 00*18 110004002840 00*5 01*5 0001090004 00*80 0200000002000c200704 00*35
  0300004038 00*844 0100 ff*106 000000000a00060006000000150000090409000502000000fb070000c845 01000000023a0300ffffffff00020002 00*8
  fb211e0b0365000000005015000054555501005455555554 00*7 010000000b01010101000000000d 6c*5 000a1c0c 00*8 04 00*13 04 00*18 110004002840 00*5
  01*5 0001090004 00*80 0200000002000c200704 00*35 0300004038 00*30 0104010006001e001a001e001a0013000d 00*45 ff*8 00*5
  1011000708090a0b0c0d0e0f 00*11 0101010400001c00500357 00*6 0600060006 00*10 5cb50b0200001c00804800000000160028f11f0202001b000c0c000b0000
  060028f11f0223001b000c0c000b1000060028f11f0251001b000c0c000b 0000060028f11f0272001b000c0c000b100006 00*5 2400210000000012000004 00*5
  380025000000001200000400
`;

export function starterSave(game) {
  const page = new Uint8Array(0x1000).fill(0xff);
  let at = 0;
  for (const piece of { [GAME_PLUS_COLOR]: PLUS_COLOR, [GAME_ID_L]: ID_L, [GAME_PS]: PS }[game].trim().split(/\s+/)) {
    const [hex, times] = piece.split("*");
    if (times) page.fill(parseInt(hex, 16), at, at += Number(times));
    else for (let i = 0; i < hex.length; i += 2) page[at++] = parseInt(hex.slice(i, i + 2), 16);
  }
  return page;
}
