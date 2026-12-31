// Names of game files that are too long for the device. It leaves a game out of its list when the file's path is longer than this, without
// a word about why (TamaBoard's board_games.h: BOARD_PATH_BYTES, 128 with the closing zero). Before version 0.9.12 it was 63 bytes.
export const PATH_BYTES = 127, PATH_BYTES_EARLIER = 63;
export const FIRST_VERSION_WITH_LONG_NAMES = "0.9.12";

const bytesOf = (text) => new TextEncoder().encode(text).length;

export function pathFits(path, most = PATH_BYTES) {
  return bytesOf(path) <= most;
}

// How long a name in that folder may be, without its ending (".bin").
export function nameRoom(folder, ending, most = PATH_BYTES) {
  return most - bytesOf(folder === "/" ? "/" : folder + "/") - bytesOf(ending);
}
