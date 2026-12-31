// The page's tabs: Home (update, install, your ROMs), Load DLC, Screenshots, Mods and Simulate multiplayer. The connection is shared by all of
// them. The chosen tab is kept in the address (#multiplayer), so a reload or a link comes back to it.
const tabs = [...document.querySelectorAll('[role="tab"]')];
const PAGES = { "#crash-log": document.getElementById("panel-crashes"), "#make-mod": document.getElementById("panel-make-mod") };   // without a tab
const NAMES = { "tab-home": "home", "tab-dlc": "dlc", "tab-screenshots": "screenshots", "tab-mods": "mods", "tab-multiplayer": "multiplayer" };

function select(tab, focus = false) {
  for (const other of tabs) {
    const on = other === tab;
    other.setAttribute("aria-selected", String(on));
    other.tabIndex = on ? 0 : -1;
    document.getElementById(other.getAttribute("aria-controls")).hidden = !on;
  }
  for (const panel of Object.values(PAGES)) panel.hidden = true;
  if (focus) tab.focus();
  const name = NAMES[tab.id];
  history.replaceState(null, "", name === "home" ? location.pathname + location.search : "#" + name);
  window.dispatchEvent(new CustomEvent("tamacube:tab", { detail: name }));   // (the multiplayer tab gets the game ready when it opens)
}

for (const tab of tabs) {
  tab.addEventListener("click", () => select(tab));
  tab.addEventListener("keydown", (event) => {   // arrow keys move between the tabs
    const at = tabs.indexOf(tab);
    if (event.key === "ArrowRight") select(tabs[(at + 1) % tabs.length], true);
    else if (event.key === "ArrowLeft") select(tabs[(at + tabs.length - 1) % tabs.length], true);
  });
}

// The crash log and Make a mod have no tab: they are opened by their address, from a link. Any tab leaves them, and so does a link to a tab.
function openByAddress() {
  const wanted = tabs.find((tab) => NAMES[tab.id] === location.hash.slice(1));
  if (wanted) return select(wanted);
  if (!PAGES[location.hash]) return;
  for (const tab of tabs) {
    tab.setAttribute("aria-selected", "false");
    document.getElementById(tab.getAttribute("aria-controls")).hidden = true;
  }
  tabs[0].tabIndex = 0;
  for (const [address, panel] of Object.entries(PAGES)) panel.hidden = address !== location.hash;
  scrollTo(0, 0);
  window.dispatchEvent(new CustomEvent("tamacube:tab", { detail: location.hash.slice(1) }));
}
window.addEventListener("hashchange", openByAddress);
openByAddress();
