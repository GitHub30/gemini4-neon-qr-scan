(function () {
  var theme = "light";
  try {
    var saved = localStorage.getItem("neonqr_g4_theme");
    var prefersDark = window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches;
    theme = saved === "dark" || saved === "light" ? saved : prefersDark ? "dark" : "light";
  } catch (e) {
    theme = "light";
  }
  document.documentElement.setAttribute("data-theme", theme);
  var meta = document.querySelector('meta[name="theme-color"]');
  if (meta) meta.setAttribute("content", theme === "dark" ? "#0b0f14" : "#f6f8fa");

  // Clickjacking defense (H-6): flag framed execution before first paint
  try {
    if (window.self !== window.top) {
      document.documentElement.setAttribute("data-framed", "1");
    }
  } catch (e) {
    document.documentElement.setAttribute("data-framed", "1");
  }
})();
