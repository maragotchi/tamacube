// The page's WebAssembly modules, each fetched and compiled once. Every link gets new Tamagotchis made from them.
const compiled = new Map();

export function wasmModule(url) {
  if (!compiled.has(url)) {
    const module = WebAssembly.compileStreaming(fetch(url));
    compiled.set(url, module);
    module.catch(() => compiled.delete(url));   // (no network just now: the next link tries again)
  }
  return compiled.get(url);
}
