"use strict";
// WebKit's default Tab traversal can skip buttons or leave a layer-shell surface.
document.addEventListener("keydown", (event) => {
  if (event.key !== "Tab" || event.ctrlKey || event.metaKey || event.altKey) return;
  if (event.isComposing) return;
  const scope = document.querySelector(
    "dialog[open], #lightbox:not([hidden]), #confirm:not([hidden]), #popover:not([hidden])",
  ) || document.body;
  const stops = Array.from(scope.querySelectorAll(
    "button, input, select, textarea, a[href], [tabindex]",
  )).filter(el => el.tabIndex >= 0 && !el.matches(":disabled") &&
    !el.closest("[inert]") && el.getClientRects().length &&
    getComputedStyle(el).visibility !== "hidden");
  event.preventDefault();
  if (!stops.length) return;
  const index = stops.indexOf(document.activeElement);
  const next = index < 0 ? (event.shiftKey ? stops.length - 1 : 0)
    : (index + (event.shiftKey ? -1 : 1) + stops.length) % stops.length;
  let target = stops[next];
  if (!event.shiftKey && event.target.matches("#find, .popover-search") &&
      target.closest(".entry, .popover-list")) {
    const current = scope.querySelector('.entry.current button:enabled, .popover-list [aria-selected="true"]');
    if (stops.includes(current)) target = current;
  }
  target.focus({ preventScroll: true });
  target.scrollIntoView({ block: "nearest", inline: "nearest" });
}, true);
