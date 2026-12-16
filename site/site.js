// Umbriel Bass site: the chain's tabs and the hero's drawing of the low-end view. No network, no storage.
(function () {
  "use strict";

  // ---- The chain: one page per station, in signal order ----
  var stations = {
    input: ["Input", "Input trim, a sub filter and calibration. To calibrate, you play your loudest note for a couple of seconds, once per bass. After that the compressor and drive respond the same way to a quiet passive bass and a hot active one.", "The Input page: trim, calibration and the sub filter, with a graph of the input level."],
    comp: ["Comp", "A compressor before the amp, with Smooth, Punch and Clean styles. Low Guard is a sidechain high-pass that stops a low B from pumping it.", "The Comp page: amount, mix, Low Guard and style, with the transfer curve and a gain reduction graph."],
    envfilter: ["Env filter", "An envelope filter with four starting sounds: Funk, Growl, Tuba and Subtle. It is new and the sounds are still being adjusted.", "The Env filter page: the four Sounds, sweep, cutoff, resonance and mix, with a graph of the filter's response."],
    split: ["Split", "A crossover. Below the split frequency (150 Hz by default) your bass stays clean, and above it the signal goes through the capture. It also has Blend, Amp and DI modes, which are matched in loudness. When you load a capture the plugin phase-aligns the two bands.", "The Split page: mode, split frequency and blend, with a graph of the two bands."],
    ampcab: ["Amp + Cab", "This is where you load the NAM capture and, if you want one, a cab impulse response. Changing either one crossfades over 30 ms.", "The Amp + Cab page: drive, grunt, attack and levels, the capture and cab slots, and a graph of the amp voicing."],
    eq: ["EQ", "Four bands after the amp: Bass, Low-mid, High-mid and Treble. You can drag the points on the curve, and the spectrum of what you're playing is drawn behind it.", "The EQ page: four bands and the curve editor with a spectrum behind it."],
    translate: ["Translate", "Adds harmonics above the fundamental so bass lines are easier to hear on phone and laptop speakers. Hold the Phone preview button to hear roughly what a phone would play. It is new and still being adjusted.", "The Translate page: amount, range and character, the Phone preview button and a graph of a phone speaker's response."],
    output: ["Output", "Output level, a noise gate and a limiter. The limiter is set to -1 dBFS and is on by default. Safe DI and True DI are two levels of bypass.", "The Output page: level, gate, limiter and the bypasses, with a graph of the output level."]
  };
  var row = document.getElementById("row");
  var tabs = Array.prototype.slice.call(row.querySelectorAll("[role=tab]"));
  var page = document.getElementById("page");
  function open(tab, focus) {
    var s = stations[tab.dataset.s];
    tabs.forEach(function (t) {
      t.setAttribute("aria-selected", t === tab ? "true" : "false");
      t.tabIndex = t === tab ? 0 : -1;
    });
    page.setAttribute("aria-labelledby", tab.id);
    document.getElementById("page-name").textContent = s[0];
    document.getElementById("page-body").textContent = s[1];
    var shot = document.getElementById("page-shot");
    shot.src = "images/page-" + tab.dataset.s + ".png";
    shot.alt = s[2];
    if (focus) { tab.focus(); tab.scrollIntoView({ block: "nearest", inline: "nearest" }); }
  }
  tabs.forEach(function (tab, i) {
    tab.addEventListener("click", function () { open(tab, false); });
    tab.addEventListener("keydown", function (e) {
      var to = e.key === "ArrowRight" ? i + 1 : e.key === "ArrowLeft" ? i - 1 : e.key === "Home" ? 0 : e.key === "End" ? tabs.length - 1 : -1;
      if (to < 0 || to >= tabs.length || to === i) return;
      e.preventDefault();
      open(tabs[to], true);
    });
  });
  open(document.getElementById("t-split"), false);

  // ---- The low-end view: a drawing of what the plugin's window shows (not audio) ----
  var LOW = 25, HIGH = 2000, MIN = 60, MAX = 400;
  var COLS = 360, ROWS = 96;
  var canvas = document.getElementById("sonar"), ctx = canvas.getContext("2d");
  var small = document.createElement("canvas");
  small.width = COLS; small.height = ROWS;
  var sctx = small.getContext("2d"), image = sctx.createImageData(COLS, ROWS);
  var energy = new Float32Array(COLS * ROWS);
  var splitHz = 150;
  var plot = document.getElementById("plot"), handle = document.getElementById("split");

  function frac(hz) { return Math.log(hz / LOW) / Math.log(HIGH / LOW); }
  function hzAt(f) { return LOW * Math.pow(HIGH / LOW, f); }

  // A plucked riff: each note is a stack of harmonics, the higher ones dying sooner.
  var riff = [41.2, 41.2, 49.0, 55.0, 73.4, 55.0, 49.0, 36.7, 41.2, 61.7, 55.0, 41.2];
  var NOTE_ROWS = 20, clock = 0;
  function nextRow() {
    energy.copyWithin(COLS, 0, COLS * (ROWS - 1));      // older rows move down
    var f0 = riff[Math.floor(clock / NOTE_ROWS) % riff.length], t = clock % NOTE_ROWS;
    // The body of the note: a broad wash under the harmonics, strongest at the bottom, so the picture reads as bands
    // of sound and not as separate bars.
    var body = (1 - Math.exp(-(t + 0.4) / 0.9)) * Math.exp(-t / 16);
    for (var c = 0; c < COLS; c++) energy[c] = 0.34 * body * Math.exp(-2.4 * c / COLS);
    for (var h = 1; h <= 18; h++) {
      var hz = f0 * h;
      if (hz >= HIGH) break;
      var level = Math.pow(h, -0.75) * (1 - Math.exp(-(t + 0.4) / 0.9)) * Math.exp(-t / (30 / (1 + 0.3 * h)));
      var centre = frac(hz) * COLS;
      for (var c2 = Math.max(0, Math.floor(centre - 9)); c2 <= Math.min(COLS - 1, Math.ceil(centre + 9)); c2++) {
        var d = (c2 - centre) / 3.2;
        energy[c2] += level * Math.exp(-d * d);
      }
    }
    clock++;
  }
  function paint() {
    var splitCol = frac(splitHz) * COLS, px = image.data;
    for (var r = 0; r < ROWS; r++) {
      for (var c = 0; c < COLS; c++) {
        var e = energy[r * COLS + c], amp = c >= splitCol;
        // The amp band is driven: quieter harmonics come up. The clean band is left as played.
        var v = amp ? Math.pow(Math.min(1, e * 2.2), 0.5) : Math.min(1, e * 1.5);
        var i = (r * COLS + c) * 4;
        px[i] = 6 + v * ((amp ? 227 : 134) - 6);
        px[i + 1] = 7 + v * ((amp ? 214 : 207) - 7);
        px[i + 2] = 8 + v * ((amp ? 188 : 196) - 8);
        px[i + 3] = 255;
      }
    }
    sctx.putImageData(image, 0, 0);
    ctx.imageSmoothingEnabled = true;
    ctx.drawImage(small, 0, 0, canvas.width, canvas.height);
  }
  function place() {
    var f = frac(splitHz) * 100;
    handle.style.left = f + "%";
    handle.setAttribute("aria-valuenow", String(Math.round(splitHz)));
    handle.setAttribute("aria-valuetext", Math.round(splitHz) + " hertz");
    document.getElementById("split-read").textContent = "Clean below " + Math.round(splitHz) + " Hz, amp above";
    document.getElementById("tag-clean").style.left = f / 2 + "%";
    document.getElementById("tag-amp").style.left = f + (100 - f) / 2.6 + "%";
  }
  function setSplit(hz) {
    splitHz = Math.min(MAX, Math.max(MIN, hz));
    place();
    paint();
  }
  function fromPointer(e) {
    var box = plot.getBoundingClientRect();
    setSplit(hzAt((e.clientX - box.left) / box.width));
  }
  var dragging = false;
  plot.addEventListener("pointerdown", function (e) { dragging = true; plot.setPointerCapture(e.pointerId); fromPointer(e); e.preventDefault(); });
  plot.addEventListener("pointermove", function (e) { if (dragging) fromPointer(e); });
  ["pointerup", "pointercancel"].forEach(function (n) { plot.addEventListener(n, function () { dragging = false; }); });
  handle.addEventListener("keydown", function (e) {
    var step = e.shiftKey ? 1 : 5;
    var to = e.key === "ArrowRight" || e.key === "ArrowUp" ? splitHz + step : e.key === "ArrowLeft" || e.key === "ArrowDown" ? splitHz - step
           : e.key === "Home" ? MIN : e.key === "End" ? MAX : null;
    if (to === null) return;
    e.preventDefault();
    setSplit(to);
  });

  // The axis: the open strings of a five-string, then round numbers, as on the plugin.
  var axis = document.getElementById("axis");
  [["B", 30.9, true], ["E", 41.2, true], ["A", 55, true], ["D", 73.4, true], ["G", 98, true], ["200", 200], ["500", 500], ["1k", 1000]].forEach(function (m) {
    var span = document.createElement("span");
    span.textContent = m[0];
    span.style.left = frac(m[1]) * 100 + "%";
    if (m[2]) span.className = "string";
    axis.appendChild(span);
  });

  for (var k = 0; k < ROWS; k++) nextRow();             // a full picture before the first frame
  place();
  paint();

  // It moves only while it is on screen, and not at all for people who ask for less motion.
  var still = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  var visible = true, last = 0;
  if ("IntersectionObserver" in window)
    new IntersectionObserver(function (entries) { visible = entries[0].isIntersecting; }).observe(canvas);
  function frame(now) {
    if (visible && !document.hidden && now - last > 45) { last = now; nextRow(); paint(); }
    requestAnimationFrame(frame);
  }
  if (!still) requestAnimationFrame(frame);
})();
