// FreqFreaks site: navigation, lightbox, downloads, guide contents and the spectrum demo.
(function () {
  "use strict";
  document.documentElement.classList.remove("no-js");

  var REPO = "AlLayan-cyber/Freqfreaks";
  var $ = function (s, r) { return (r || document).querySelector(s); };
  var $$ = function (s, r) { return Array.prototype.slice.call((r || document).querySelectorAll(s)); };
  var reduceMotion = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  var FF = window.FF || { lang: "ru", t: {}, langs: {} };
  var ACTIONS = "https://github.com/" + REPO + "/actions/workflows/build.yml";
  function esc(v) { return String(v).replace(/[&<>"']/g, function (c) { return "&#" + c.charCodeAt(0) + ";"; }); }
  // A text of this page's language; {name} is filled from vars (escaped unless the text is the HTML).
  function t(key, vars) {
    var s = FF.t[key] || key;
    return s.replace(/\{(\w+)\}/g, function (m, k) { return vars && k in vars ? vars[k] : m; });
  }
  function store(k, v) { try { if (v === undefined) return localStorage.getItem(k); localStorage.setItem(k, v); } catch (e) { return null; } }

  /* ---------- language menu ---------- */
  var langMenu = $("details.lang");
  if (langMenu) {
    document.addEventListener("click", function (e) { if (!langMenu.contains(e.target)) langMenu.open = false; });
    document.addEventListener("keydown", function (e) { if (e.key === "Escape") langMenu.open = false; });
  }
  $$("[data-lang]").forEach(function (a) {
    a.addEventListener("click", function () { store("ff-lang", a.dataset.lang); });
  });

  // First visit in another language: offer (never force) the visitor's own language.
  (function suggestLanguage() {
    var bar = $(".lang-suggest");
    if (!bar || store("ff-lang")) return;
    var wanted = (navigator.languages || [navigator.language || ""]).map(function (l) { return String(l).slice(0, 2).toLowerCase(); });
    var pick = null;
    for (var i = 0; i < wanted.length && !pick; i++) if (FF.langs[wanted[i]]) pick = wanted[i];
    if (!pick || pick === FF.lang) return;
    var L = FF.langs[pick];
    bar.setAttribute("lang", L.html);
    bar.innerHTML = '<span>' + esc(L.suggest) + '</span><a class="btn btn-primary btn-sm" href="' + esc(L.href) + '">' + esc(L.switch) +
      '</a><button type="button" class="btn btn-ghost btn-sm">' + esc(L.stay) + '</button>';
    bar.hidden = false;
    $("a", bar).addEventListener("click", function () { store("ff-lang", pick); });
    $("button", bar).addEventListener("click", function () { store("ff-lang", FF.lang); bar.hidden = true; });
  })();

  /* ---------- mobile navigation ---------- */
  var toggle = $(".nav-toggle"), nav = $(".nav");
  if (toggle && nav) {
    toggle.addEventListener("click", function () {
      var open = nav.classList.toggle("open");
      toggle.setAttribute("aria-expanded", open ? "true" : "false");
    });
  }

  /* ---------- footer year ---------- */
  $$("[data-year]").forEach(function (el) { el.textContent = new Date().getFullYear(); });

  /* ---------- reveal on scroll ---------- */
  var reveals = $$(".reveal");
  if ("IntersectionObserver" in window && !reduceMotion) {
    var io = new IntersectionObserver(function (entries) {
      entries.forEach(function (e) { if (e.isIntersecting) { e.target.classList.add("in"); io.unobserve(e.target); } });
    }, { rootMargin: "0px 0px -8% 0px" });
    reveals.forEach(function (el) { io.observe(el); });
  } else {
    reveals.forEach(function (el) { el.classList.add("in"); });
  }

  /* ---------- lightbox ---------- */
  var box = document.createElement("div");
  box.className = "lightbox";
  box.setAttribute("role", "dialog");
  box.setAttribute("aria-modal", "true");
  box.setAttribute("aria-label", t("shot"));
  box.innerHTML = '<img alt=""><button type="button" aria-label="' + esc(t("close")) + '">×</button>';
  document.body.appendChild(box);
  var lastFocus = null;
  function closeBox() { box.classList.remove("open"); if (lastFocus) lastFocus.focus(); }
  box.addEventListener("click", closeBox);
  document.addEventListener("keydown", function (e) { if (e.key === "Escape" && box.classList.contains("open")) closeBox(); });
  $$("[data-zoom]").forEach(function (el) {
    el.addEventListener("click", function (e) {
      e.preventDefault();
      var img = $("img", el);
      var big = $("img", box);
      big.src = el.getAttribute("href") || img.src;
      big.alt = img ? img.alt : "";
      lastFocus = el;
      box.classList.add("open");
      $("button", box).focus();
    });
  });

  /* ---------- tabs ---------- */
  $$("[role=tablist]").forEach(function (list) {
    var tabs = $$("[role=tab]", list);
    function select(tab) {
      tabs.forEach(function (t) {
        var on = t === tab;
        t.setAttribute("aria-selected", on ? "true" : "false");
        t.tabIndex = on ? 0 : -1;
        var panel = document.getElementById(t.getAttribute("aria-controls"));
        if (panel) panel.hidden = !on;
      });
    }
    tabs.forEach(function (t, i) {
      t.addEventListener("click", function () { select(t); });
      t.addEventListener("keydown", function (e) {
        var d = e.key === "ArrowRight" ? 1 : e.key === "ArrowLeft" ? -1 : 0;
        if (!d) return;
        var n = tabs[(i + d + tabs.length) % tabs.length];
        select(n); n.focus();
      });
    });
    list.selectTab = function (id) { var t = tabs.filter(function (x) { return x.dataset.os === id; })[0]; if (t) select(t); };
  });

  // Links that open a tab, e.g. "how to unblock on macOS" → the macOS install tab.
  $$("[data-tab]").forEach(function (a) {
    a.addEventListener("click", function () {
      var list = $("[role=tablist]");
      if (list && list.selectTab) list.selectTab(a.dataset.tab);
    });
  });

  /* ---------- copy buttons on commands ---------- */
  $$("pre").forEach(function (pre) {
    var code = $("code", pre) || pre;
    var btn = document.createElement("button");
    btn.type = "button";
    btn.className = "copy";
    btn.textContent = t("copy");
    btn.setAttribute("aria-label", t("copy_aria"));
    pre.appendChild(btn);
    function done(ok) {
      btn.textContent = ok ? t("copied") : t("copy_sel");
      btn.classList.toggle("ok", ok);
      setTimeout(function () { btn.textContent = t("copy"); btn.classList.remove("ok"); }, 2000);
    }
    function selectText() {
      var r = document.createRange(); r.selectNodeContents(code);
      var sel = window.getSelection(); sel.removeAllRanges(); sel.addRange(r);
      done(false);
    }
    btn.addEventListener("click", function () {
      var text = code.textContent.replace(/\s+$/, "") + "\n";
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(function () { done(true); }, selectText);
      } else selectText();
    });
  });

  /* ---------- guide: highlight the section in view ---------- */
  var tocLinks = $$(".toc a[href^='#']");
  if (tocLinks.length && "IntersectionObserver" in window) {
    var byId = {};
    tocLinks.forEach(function (a) { byId[a.getAttribute("href").slice(1)] = a; });
    var spy = new IntersectionObserver(function (entries) {
      entries.forEach(function (e) {
        if (!e.isIntersecting) return;
        tocLinks.forEach(function (a) { a.classList.remove("active"); });
        var a = byId[e.target.id];
        if (a) a.classList.add("active");
      });
    }, { rootMargin: "-20% 0px -70% 0px" });
    Object.keys(byId).forEach(function (id) { var s = document.getElementById(id); if (s) spy.observe(s); });
  }

  /* ---------- download page ---------- */
  function detectOS() {
    var p = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";
    var ua = navigator.userAgent || "";
    var s = (p + " " + ua).toLowerCase();
    if (/iphone|ipad|android/.test(s)) return null;
    if (/win/.test(s)) return "windows";
    if (/mac/.test(s)) return "macos";
    if (/linux|x11/.test(s)) return "linux";
    return null;
  }
  var locale = (FF.langs[FF.lang] && FF.langs[FF.lang].html) || "ru";
  function fmtSize(b) {
    return b > 1048576 ? (b / 1048576).toLocaleString(locale, { maximumFractionDigits: 1 }) + " " + t("mb") : Math.round(b / 1024) + " " + t("kb");
  }
  function fmtDate(iso) {
    try { return new Date(iso).toLocaleDateString(locale, { day: "numeric", month: "long", year: "numeric" }); }
    catch (e) { return iso.slice(0, 10); }
  }

  var osCards = $$("[data-os-card]");
  if (osCards.length) {
    var os = detectOS();
    if (os) {
      osCards.forEach(function (c) { if (c.dataset.osCard === os) c.classList.add("detected"); });
      var list = $("[role=tablist]");
      if (list && list.selectTab) list.selectTab(os);
    }

    var status = $("#release-status");
    fetch("https://api.github.com/repos/" + REPO + "/releases/latest", { headers: { Accept: "application/vnd.github+json" } })
      .then(function (r) { if (!r.ok) throw new Error(String(r.status)); return r.json(); })
      .then(function (rel) {
        var assets = {};
        (rel.assets || []).forEach(function (a) { assets[a.name.toLowerCase()] = a; });
        osCards.forEach(function (card) {
          var key = "freqfreaks-" + card.dataset.osCard + ".zip";
          var a = assets[key], btn = $("a.btn-primary", card), meta = $(".meta", card);
          if (a) {
            btn.href = a.browser_download_url;
            meta.textContent = t("meta", { tag: rel.tag_name, size: fmtSize(a.size), n: a.download_count.toLocaleString(locale) });
          } else {
            meta.textContent = t("no_build", { tag: rel.tag_name });
          }
        });
        var pdf = assets["freqfreaks-manual-ru.pdf"];
        if (pdf) $$("[data-manual-pdf]").forEach(function (l) { l.href = pdf.browser_download_url; });
        if (status) status.innerHTML = '<span class="pulse ok"></span>' +
          t("release_ok", { tag: esc(rel.tag_name), date: esc(fmtDate(rel.published_at)), url: esc(rel.html_url) });
      })
      .catch(function (err) {
        if (!status) return;
        var none = err && err.message === "404";
        if (none) osCards.forEach(function (c) { var b = $("a.btn-primary", c); b.setAttribute("aria-disabled", "true"); $(".meta", c).textContent = t("soon"); });
        status.innerHTML = '<span class="pulse wait"></span>' + t(none ? "release_none" : "release_fail", { actions: ACTIONS });
      });
  }

  /* ---------- hero: live spectrum demo ---------- */
  var canvas = $("#demo");
  if (canvas && canvas.getContext) {
    var ctx = canvas.getContext("2d");
    var processed = true;
    $$("[data-ab]").forEach(function (b) {
      b.addEventListener("click", function () {
        processed = b.dataset.ab === "b";
        $$("[data-ab]").forEach(function (x) { x.setAttribute("aria-pressed", x === b ? "true" : "false"); });
        if (reduceMotion) draw(4);
      });
    });

    var N = 160, fLo = 30, fHi = 18000;
    function freqAt(i) { return fLo * Math.pow(fHi / fLo, i / (N - 1)); }
    function bell(f, c, w) { var x = Math.log2(f / c) / w; return Math.exp(-x * x); }

    // Guitar-ish track and vocal-ish reference, in dB.
    function trackDb(f, t) {
      return -30 + 18 * bell(f, 220, 1.4) + 14 * bell(f, 1400, 1.3) + 6 * bell(f, 3200, .9)
        - 22 * Math.max(0, Math.log2(f / 6000)) - 18 * Math.max(0, Math.log2(90 / f))
        + 2.2 * Math.sin(t * 1.3 + Math.log2(f) * 2.1) + 1.2 * Math.sin(t * 2.9 + f / 900);
    }
    function refDb(f, t) {
      var env = .55 + .45 * Math.sin(t * .9) * Math.sin(t * .37 + 1);
      return -40 + env * (26 * bell(f, 2400, .75) + 14 * bell(f, 900, .6) + 10 * bell(f, 4800, .5))
        - 20 * Math.max(0, Math.log2(f / 9000)) - 30 * Math.max(0, Math.log2(180 / f))
        + 1.5 * Math.sin(t * 3.1 + Math.log2(f) * 3);
    }

    var smooth = new Float32Array(N);
    function resize() {
      var r = canvas.getBoundingClientRect(), d = Math.min(window.devicePixelRatio || 1, 2);
      canvas.width = Math.round(r.width * d); canvas.height = Math.round(r.height * d);
      ctx.setTransform(d, 0, 0, d, 0, 0);
    }
    resize();
    window.addEventListener("resize", resize);

    function draw(t) {
      var W = canvas.clientWidth, H = canvas.clientHeight;
      var top = 54, bot = H - 22, dbTop = 0, dbBot = -60;
      function y(db) { return top + (dbTop - db) / (dbTop - dbBot) * (bot - top); }
      function x(i) { return i / (N - 1) * W; }
      ctx.clearRect(0, 0, W, H);

      // grid
      ctx.strokeStyle = "#1c222b"; ctx.lineWidth = 1; ctx.fillStyle = "#4b5563"; ctx.font = "10px system-ui, sans-serif";
      [50, 100, 200, 500, 1000, 2000, 5000, 10000].forEach(function (f) {
        var gx = Math.log(f / fLo) / Math.log(fHi / fLo) * W;
        ctx.beginPath(); ctx.moveTo(gx, top - 6); ctx.lineTo(gx, bot); ctx.stroke();
        ctx.fillText(f >= 1000 ? f / 1000 + "k" : String(f), gx + 3, H - 8);
      });

      // amount of release per bin
      var tr = [], rf = [], space = [], eq = [], miss = [];
      for (var i = 0; i < N; i++) {
        var f = freqAt(i), a = trackDb(f, t), r = refDb(f, t);
        var need = Math.max(0, Math.min(12, (a - r + 4) * .55)) * Math.min(1, Math.max(0, (r + 34) / 10));
        smooth[i] += (need - smooth[i]) * .12;
        var c = smooth[i], sp = f > 150 ? c * .62 : 0, e = Math.min(6, c - sp);
        tr.push(a); rf.push(r); space.push(sp); eq.push(e); miss.push(Math.max(0, c - sp - e));
      }
      for (var k = 1; k < N - 1; k++) { eq[k] = (eq[k - 1] + eq[k] * 2 + eq[k + 1]) / 4; }

      // track before: fill
      ctx.beginPath(); ctx.moveTo(0, bot);
      for (i = 0; i < N; i++) ctx.lineTo(x(i), y(tr[i]));
      ctx.lineTo(W, bot); ctx.closePath();
      var g = ctx.createLinearGradient(0, top, 0, bot);
      g.addColorStop(0, "rgba(96,165,250,.34)"); g.addColorStop(1, "rgba(96,165,250,.04)");
      ctx.fillStyle = g; ctx.fill();

      // track after: line
      if (processed) {
        ctx.beginPath();
        for (i = 0; i < N; i++) { var v = y(tr[i] - space[i] * .5 - eq[i]); i ? ctx.lineTo(x(i), v) : ctx.moveTo(x(i), v); }
        ctx.strokeStyle = "#e6eaf0"; ctx.lineWidth = 1.6; ctx.stroke();
      }

      // reference: dashed magenta
      ctx.beginPath();
      for (i = 0; i < N; i++) { var rv = y(rf[i]); i ? ctx.lineTo(x(i), rv) : ctx.moveTo(x(i), rv); }
      ctx.setLineDash([5, 4]); ctx.strokeStyle = "#e879f9"; ctx.lineWidth = 1.6; ctx.stroke(); ctx.setLineDash([]);

      // carve wave on top: Space (teal) then EQ (amber) then the red edge
      if (processed) {
        var base = 8, scale = 3.2;
        function band(arrA, arrB, colour) {
          ctx.beginPath(); ctx.moveTo(0, base + arrA[0] * scale);
          for (var j = 0; j < N; j++) ctx.lineTo(x(j), base + arrA[j] * scale);
          for (j = N - 1; j >= 0; j--) ctx.lineTo(x(j), base + arrB[j] * scale);
          ctx.closePath(); ctx.fillStyle = colour; ctx.fill();
        }
        var zero = [], s1 = [], s2 = [], s3 = [];
        for (i = 0; i < N; i++) { zero.push(0); s1.push(space[i] * .5); s2.push(space[i] * .5 + eq[i]); s3.push(space[i] * .5 + eq[i] + miss[i]); }
        band(zero, s1, "rgba(61,214,198,.85)");
        band(s1, s2, "rgba(245,165,36,.85)");
        band(s2, s3, "rgba(255,93,93,.9)");
      }
    }

    if (reduceMotion) { draw(4); }
    else {
      var t0 = null, visible = true;
      if ("IntersectionObserver" in window) new IntersectionObserver(function (e) { visible = e[0].isIntersecting; }).observe(canvas);
      (function loop(ts) {
        if (t0 === null) t0 = ts;
        if (visible && !document.hidden) draw((ts - t0) / 1000);
        requestAnimationFrame(loop);
      })(performance.now());
    }
  }
})();
