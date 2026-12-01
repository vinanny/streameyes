const fileInput = document.querySelector("#file");
const filenameNode = document.querySelector("#filename");
const messageNode = document.querySelector("#message");
const summaryNode = document.querySelector("#summary");
const frameNode = document.querySelector("#frame");
const hexNode = document.querySelector("#hex");
const hexNote = document.querySelector("#hex-note");
const chart = document.querySelector("#chart");
const chartEmpty = document.querySelector("#chart-empty");
const tip = document.querySelector("#tip");

const stride = 8;
const barWidth = 6;
const chartHeight = 180;
const hexLimit = 256;

const state = {
  stream: null,
  frames: [],
  selected: -1,
  generation: 0
};

fileInput.addEventListener("change", () => {
  const chosen = fileInput.files[0];
  if (!chosen) return;
  chosen.arrayBuffer().then((buffer) => openBuffer(buffer, chosen.name));
});

chart.addEventListener("mousemove", (event) => {
  const index = frameAt(event);
  if (index < 0) {
    tip.hidden = true;
    return;
  }
  const frame = state.frames[index];
  tip.hidden = false;
  tip.textContent = [
    "帧号 " + frame.index,
    "类型 " + typeName(frame),
    "字节 " + frame.bytes,
    "偏移 " + frame.offset,
    "POC " + frame.poc,
    "QP " + frame.qp
  ].join("\n");
  tip.style.left = (event.clientX + 14) + "px";
  tip.style.top = (event.clientY + 14) + "px";
});

chart.addEventListener("mouseleave", () => {
  tip.hidden = true;
});

chart.addEventListener("click", (event) => {
  const index = frameAt(event);
  if (index < 0) return;
  selectFrame(index);
});

function frameAt(event) {
  if (state.frames.length === 0) return -1;
  const rect = chart.getBoundingClientRect();
  const x = event.clientX - rect.left;
  const index = Math.floor(x / stride);
  if (index < 0 || index >= state.frames.length) return -1;
  return index;
}

function typeName(frame) {
  return frame.idr ? frame.type + "（IDR）" : frame.type;
}

function showNumber(value) {
  if (value == null || Number.isNaN(value)) return "未知";
  if (Number.isInteger(value)) return String(value);
  return String(Math.round(value * 1000) / 1000);
}

function showDuration(count, rate) {
  if (rate == null || rate <= 0) return "未知";
  return showNumber(count / rate) + " 秒";
}

function showMessage(text) {
  messageNode.hidden = !text;
  messageNode.textContent = text || "";
}

function fillFacts(node, rows) {
  node.replaceChildren();
  rows.forEach((row) => {
    const wrap = document.createElement("div");
    const term = document.createElement("dt");
    const value = document.createElement("dd");
    term.textContent = row[0];
    value.textContent = row[1];
    wrap.append(term, value);
    node.append(wrap);
  });
}

function drawChart() {
  const frames = state.frames;
  chartEmpty.hidden = frames.length > 0;
  chart.hidden = frames.length === 0;
  if (frames.length === 0) {
    chart.width = 0;
    chart.height = 0;
    return;
  }
  const width = frames.length * stride;
  const dpr = window.devicePixelRatio || 1;
  chart.width = Math.floor(width * dpr);
  chart.height = Math.floor(chartHeight * dpr);
  chart.style.width = width + "px";
  chart.style.height = chartHeight + "px";
  const ctx = chart.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, width, chartHeight);
  let maxBytes = 1;
  frames.forEach((frame) => {
    if (frame.bytes > maxBytes) maxBytes = frame.bytes;
  });
  const colors = { I: "#e15a4a", P: "#4c8dff", B: "#3cba7a" };
  frames.forEach((frame, index) => {
    const height = Math.max(2, (frame.bytes / maxBytes) * (chartHeight - 8));
    const y = chartHeight - height;
    ctx.fillStyle = colors[frame.type] || "#8b95a3";
    ctx.fillRect(index * stride, y, barWidth, height);
    if (index === state.selected) {
      ctx.strokeStyle = "#f5d76e";
      ctx.lineWidth = 1;
      ctx.strokeRect(index * stride + 0.5, y + 0.5, barWidth - 1, height - 1);
    }
  });
}

function formatHex(bytes, baseOffset) {
  const lines = [];
  for (let i = 0; i < bytes.length; i += 16) {
    const chunk = bytes.slice(i, i + 16);
    const parts = [];
    for (let j = 0; j < 16; j += 1) {
      if (j === 8) parts.push("");
      parts.push(j < chunk.length ? chunk[j].toString(16).padStart(2, "0") : "  ");
    }
    let ascii = "";
    chunk.forEach((value) => {
      ascii += value >= 32 && value <= 126 ? String.fromCharCode(value) : ".";
    });
    const address = (baseOffset + i).toString(16).padStart(8, "0");
    lines.push(address + "  " + parts.join(" ") + "  " + ascii);
  }
  return lines.join("\n");
}

async function loadHex(frame, ticket) {
  const shown = Math.min(frame.bytes, hexLimit);
  hexNote.textContent = shown < frame.bytes
    ? "共 " + frame.bytes + " 字节，这里显示前 " + shown + " 字节"
    : "共 " + frame.bytes + " 字节";
  hexNode.textContent = "";
  if (shown === 0) return;
  const response = await fetch("/api/bytes?offset=" + frame.offset + "&length=" + shown);
  if (ticket !== state.generation) return;
  if (!response.ok) {
    const data = await response.json();
    throw new Error(data.error || "无法读取这段字节");
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (ticket !== state.generation) return;
  hexNode.textContent = formatHex(bytes, frame.offset);
}

function selectFrame(index) {
  state.selected = index;
  drawChart();
  const frame = state.frames[index];
  fillFacts(frameNode, [
    ["帧号", String(frame.index)],
    ["类型", typeName(frame)],
    ["字节数", String(frame.bytes)],
    ["偏移", String(frame.offset)],
    ["POC", String(frame.poc)],
    ["QP", String(frame.qp)],
    ["slice 数", String(frame.sliceCount)]
  ]);
  const ticket = state.generation;
  loadHex(frame, ticket).catch((error) => {
    if (ticket !== state.generation) return;
    showMessage(error.message || "无法读取这段字节");
  });
}

function clearView() {
  state.stream = null;
  state.frames = [];
  state.selected = -1;
  summaryNode.replaceChildren();
  frameNode.replaceChildren();
  hexNode.textContent = "";
  hexNote.textContent = "";
  tip.hidden = true;
  drawChart();
}

function showStream(data) {
  state.stream = data;
  state.frames = Array.isArray(data.frames) ? data.frames : [];
  const rate = data.frameRate;
  fillFacts(summaryNode, [
    ["档次", data.profile || "未知"],
    ["等级", data.level || "未知"],
    ["色度", data.chroma || "未知"],
    ["分辨率", data.width + "×" + data.height],
    ["帧率", showNumber(rate)],
    ["时长", showDuration(data.frameCount, rate)],
    ["总帧数", String(data.frameCount)],
    ["I 帧", String(data.countI)],
    ["P 帧", String(data.countP)],
    ["B 帧", String(data.countB)],
    ["平均帧大小", String(data.averageFrameBytes) + " 字节"],
    ["QP 最小", showNumber(data.qpMin)],
    ["QP 最大", showNumber(data.qpMax)]
  ]);
  if (state.frames.length === 0) {
    state.selected = -1;
    drawChart();
    frameNode.replaceChildren();
    hexNode.textContent = "";
    hexNote.textContent = "";
    return;
  }
  selectFrame(0);
}

async function openBuffer(buffer, name) {
  const ticket = ++state.generation;
  showMessage("");
  filenameNode.textContent = name;
  tip.hidden = true;
  const response = await fetch("/api/open?name=" + encodeURIComponent(name), {
    method: "POST",
    body: buffer
  });
  if (ticket !== state.generation) return;
  if (!response.ok) {
    let message = "无法分析这个文件";
    try {
      const data = await response.json();
      if (data.error) message = data.error;
    } catch (error) {
      message = "无法分析这个文件";
    }
    showMessage(message);
    clearView();
    return;
  }
  const data = await response.json();
  if (ticket !== state.generation) return;
  showStream(data);
}

window.addEventListener("resize", () => {
  if (state.frames.length > 0) drawChart();
});
