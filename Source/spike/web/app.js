// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// UI spike (N17): plain ES module, no build step. JUCE's bridge module (index.js) is served by the plugin's resource
// provider straight from the pinned JUCE tree.
import * as Juce from "./index.js";

const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
const startDeg = -135, endDeg = 135;

function arcPath(r, fromDeg, toDeg) {
  const p = (deg) => {
    const a = (deg - 90) * Math.PI / 180;
    return `${50 + r * Math.cos(a)} ${50 + r * Math.sin(a)}`;
  };
  const large = toDeg - fromDeg > 180 ? 1 : 0;
  return `M ${p(fromDeg)} A ${r} ${r} 0 ${large} 1 ${p(toDeg)}`;
}

function bindKnob(element) {
  const state = Juce.getSliderState(element.dataset.param);
  element.innerHTML = `<span class="name"></span>
    <svg viewBox="0 0 100 100" aria-hidden="true"><path class="track"/><path class="value"/>
    <circle class="cap" cx="50" cy="50" r="30"/><line class="pointer" x1="50" y1="50" x2="50" y2="24"/></svg>
    <span class="readout"></span>`;
  element.tabIndex = 0;
  element.setAttribute("role", "slider");
  element.setAttribute("aria-valuemin", "0");
  element.setAttribute("aria-valuemax", "100");
  const name = element.querySelector(".name"), readout = element.querySelector(".readout");
  const track = element.querySelector(".track"), value = element.querySelector(".value");
  const pointer = element.querySelector(".pointer");
  track.setAttribute("d", arcPath(42, startDeg, endDeg));

  const render = () => {
    const n = state.getNormalisedValue();
    const deg = startDeg + n * (endDeg - startDeg);
    value.setAttribute("d", arcPath(42, startDeg, Math.max(startDeg + 0.01, deg)));
    pointer.setAttribute("transform", `rotate(${deg} 50 50)`);
    const unit = state.properties.label ? ` ${state.properties.label}` : "";
    const text = `${state.getScaledValue().toFixed(state.properties.label ? 1 : 2)}${unit}`;
    readout.textContent = text;
    element.setAttribute("aria-valuenow", String(Math.round(n * 100)));
    element.setAttribute("aria-valuetext", text);
  };
  const renderProperties = () => {
    name.textContent = state.properties.name;
    element.setAttribute("aria-label", state.properties.name);
    render();
  };
  state.valueChangedEvent.addListener(render);
  state.propertiesChangedEvent.addListener(renderProperties);
  renderProperties();

  const nudge = (delta) => state.setNormalisedValue(Math.min(1, Math.max(0, state.getNormalisedValue() + delta)));
  let lastY = null;
  element.addEventListener("pointerdown", (e) => {
    element.setPointerCapture(e.pointerId);
    lastY = e.clientY;
    state.sliderDragStarted();
  });
  element.addEventListener("pointermove", (e) => {
    if (lastY === null) return;
    nudge((lastY - e.clientY) / (e.shiftKey ? 800 : 200));
    lastY = e.clientY;
  });
  const end = () => {
    if (lastY !== null) {
      lastY = null;
      state.sliderDragEnded();
    }
  };
  element.addEventListener("pointerup", end);
  element.addEventListener("pointercancel", end);
  element.addEventListener("keydown", (e) => {
    const step = e.shiftKey ? 0.1 : 0.01;
    const deltas = { ArrowUp: step, ArrowRight: step, ArrowDown: -step, ArrowLeft: -step, PageUp: 0.1, PageDown: -0.1 };
    if (e.key in deltas) {
      state.sliderDragStarted();
      nudge(deltas[e.key]);
      state.sliderDragEnded();
      e.preventDefault();
    }
  });
}

function bindToggle(element) {
  const state = Juce.getToggleState(element.id);
  const render = () => element.setAttribute("aria-checked", String(state.getValue()));
  state.valueChangedEvent.addListener(render);
  state.propertiesChangedEvent.addListener(() => {
    element.textContent = state.properties.name;
    render();
  });
  element.addEventListener("click", () => state.setValue(!state.getValue()));
  render();
}

function bindChoice(element) {
  const state = Juce.getComboBoxState(element.id);
  const renderProperties = () => {
    element.replaceChildren(...state.properties.choices.map((c, i) => new Option(c, String(i))));
    element.value = String(state.getChoiceIndex());
  };
  state.valueChangedEvent.addListener(() => { element.value = String(state.getChoiceIndex()); });
  state.propertiesChangedEvent.addListener(renderProperties);
  element.addEventListener("change", () => state.setChoiceIndex(Number(element.value)));
  renderProperties();
}

function startSonar() {
  const canvas = document.getElementById("spectrogram");
  const ctx = canvas.getContext("2d", { alpha: false });
  const meter = document.getElementById("meter");
  const rgb = (hex) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
  const mix = (a, b, t) => a.map((v, i) => Math.round(v + (b[i] - v) * t));
  const floor = rgb(css("--sonar-floor")), mid = rgb(css("--sonar-mid")), top = rgb(css("--sonar-peak"));
  const ramp = Array.from({ length: 256 }, (_, v) => {
    const t = v / 255;
    const c = t < 0.5 ? mix(floor, mid, t * 2) : mix(mid, top, (t - 0.5) * 2);
    return `rgb(${c[0]},${c[1]},${c[2]})`;
  });
  ctx.fillStyle = ramp[0];
  ctx.fillRect(0, 0, canvas.width, canvas.height);

  let pending = null, framesDrawn = 0;
  window.__JUCE__.backend.addEventListener("sonar", (frame) => { pending = frame; });
  const reportStats = Juce.getNativeFunction("spikeStats");
  setInterval(() => reportStats(framesDrawn), 1000);

  const draw = () => {
    if (pending !== null) {
      const { bands, peak } = pending;
      pending = null;
      ctx.drawImage(canvas, -1, 0);
      for (let b = 0; b < bands.length; ++b) {
        ctx.fillStyle = ramp[bands[b]];
        ctx.fillRect(canvas.width - 1, canvas.height - 1 - b, 1, 1);
      }
      meter.style.height = `${Math.round(peak * 100)}%`;
      meter.classList.toggle("hot", peak > 0.9);
      ++framesDrawn;
    }
    requestAnimationFrame(draw);
  };
  requestAnimationFrame(draw);
}

document.querySelectorAll(".knob").forEach(bindKnob);
bindToggle(document.getElementById("bright"));
bindChoice(document.getElementById("voicing"));
startSonar();
// Report "ready" once the bound controls have been painted.
requestAnimationFrame(() => requestAnimationFrame(() => Juce.getNativeFunction("spikeReady")()));
