// The clock the other Tamagotchis run by: a beat every few milliseconds, also while the tab is covered or in the background. There a browser lets a page's own timers
// come only once a second (later once a minute), and the other Tamagotchi stood still in between; the timers of a worker go on.
const BEAT_MS = 8;
const listeners = new Set();
let worker = null, timer = null;

function beat() {
  for (const listener of [...listeners]) listener();
}

function useTimer() {
  worker = null;
  timer = setInterval(beat, BEAT_MS);
}

function start() {
  if (worker || timer) return;
  try {
    worker = new Worker(URL.createObjectURL(new Blob([`setInterval(() => postMessage(0), ${BEAT_MS});`], { type: "text/javascript" })));
    worker.onmessage = beat;
    worker.onerror = useTimer;
  } catch (e) { useTimer(); }   // (no workers here)
}

function stop() {
  if (worker) worker.terminate();
  if (timer) clearInterval(timer);
  worker = timer = null;
}

// Calls `listener` on every beat. Returns the function that ends it.
export function everyBeat(listener) {
  listeners.add(listener);
  start();
  return () => {
    listeners.delete(listener);
    if (!listeners.size) stop();
  };
}
