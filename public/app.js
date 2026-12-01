const fileInput = document.querySelector("#file");
const filenameNode = document.querySelector("#filename");
const messageNode = document.querySelector("#message");
const summaryNode = document.querySelector("#summary");
const frameNode = document.querySelector("#frame");
const hexNode = document.querySelector("#hex");
const hexNote = document.querySelector("#hex-note");
const chart = document.querySelector("#chart");
const chartScroll = document.querySelector("#chart-scroll");
const chartEmpty = document.querySelector("#chart-empty");
const tip = document.querySelector("#tip");
const treeNode = document.querySelector("#tree");
const picture = document.querySelector("#picture");
const pictureNote = document.querySelector("#picture-note");
const blockNode = document.querySelector("#block");
const orderInput = document.querySelector("#order");
const filterInput = document.querySelector("#filter");

const stride = 8;
const barWidth = 6;
const chartHeight = 180;
const hexLimit = 256;

const state = {
  source: null,
  name: "",
  frames: [],
  nodes: [],
  view: [],
  selected: -1,
  activeNode: null,
  order: "stream",
  filter: "all",
  summaryRows: [],
  frameRows: [],
  generation: 0,
  spanOn: false,
  spanFrom: 0,
  spanCount: 0,
  blocks: null,
  blockX: 0,
  blockY: 0,
  blockTicket: 0,
  pictureTicket: 0,
  viewName: "decoded",
  component: "yuv",
  yuv: null,
  yuvW: 0,
  yuvH: 0,
  fullRange: false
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
  const frame = state.view[index];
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
  showMessage("");
  selectStreamFrame(state.view[index].index, false);
});

orderInput.addEventListener("change", () => {
  state.order = orderInput.value;
  rebuildView();
  if (state.selected >= 0) {
    selectStreamFrame(state.selected, state.activeNode != null);
  }
});

filterInput.addEventListener("change", () => {
  state.filter = filterInput.value;
  rebuildView();
  const still = state.view.some((frame) => frame.index === state.selected);
  if (!still && state.view.length > 0) {
    selectStreamFrame(state.view[0].index, false);
  } else {
    drawChart();
  }
});

document.querySelector("#first").addEventListener("click", () => moveVisible(0));
document.querySelector("#prev").addEventListener("click", () => moveVisible(-1));
document.querySelector("#next").addEventListener("click", () => moveVisible(1));
document.querySelector("#last").addEventListener("click", () => moveVisible(2));
document.querySelector("#prev-i").addEventListener("click", () => jumpKind("I", -1));
document.querySelector("#next-i").addEventListener("click", () => jumpKind("I", 1));
document.querySelector("#prev-p").addEventListener("click", () => jumpKind("P", -1));
document.querySelector("#next-p").addEventListener("click", () => jumpKind("P", 1));
document.querySelector("#prev-b").addEventListener("click", () => jumpKind("B", -1));
document.querySelector("#next-b").addEventListener("click", () => jumpKind("B", 1));
document.querySelector("#prev-idr").addEventListener("click", () => jumpKind("idr", -1));
document.querySelector("#next-idr").addEventListener("click", () => jumpKind("idr", 1));
document.querySelector("#jump-index-go").addEventListener("click", jumpToIndex);
document.querySelector("#jump-offset-go").addEventListener("click", jumpToOffset);
document.querySelector("#range-frames").addEventListener("click", applyFrameRange);
document.querySelector("#range-bytes").addEventListener("click", () => {
  analyzeBytes().catch((error) => showMessage(error.message || "无法分析这个文件"));
});
document.querySelector("#range-reset").addEventListener("click", resetRange);
document.querySelector("#save-summary").addEventListener("click", () => {
  if (!state.source) {
    showMessage("请先打开文件");
    return;
  }
  download("摘要.txt", state.summaryRows);
});
document.querySelector("#save-frame").addEventListener("click", () => {
  if (state.frameRows.length === 0) {
    showMessage("尚未选择帧");
    return;
  }
  download("当前帧.txt", state.frameRows);
});
document.querySelector("#picture-view").addEventListener("change", (event) => {
  state.viewName = event.target.value;
  if (state.selected < 0) return;
  loadPicture(state.selected).then((ok) => {
    if (ok) drawPicture();
  }).catch((error) => showMessage(error.message || "没有这一帧"));
});
document.querySelector("#picture-component").addEventListener("change", (event) => {
  state.component = event.target.value;
  if (state.yuv) drawPicture();
});
document.querySelector("#save-yuv").addEventListener("click", () => {
  if (!state.yuv || state.selected < 0) {
    showMessage("请先打开文件");
    return;
  }
  downloadBytes("frame-" + state.selected + "-" + state.viewName + ".yuv", state.yuv);
});

function frameAt(event) {
  if (state.view.length === 0) return -1;
  const rect = chart.getBoundingClientRect();
  const index = Math.floor((event.clientX - rect.left) / stride);
  if (index < 0 || index >= state.view.length) return -1;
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

function accept(frame, filter) {
  if (filter === "I") return frame.type === "I";
  if (filter === "P") return frame.type === "P";
  if (filter === "B") return frame.type === "B";
  if (filter === "IP") return frame.type === "I" || frame.type === "P";
  if (filter === "idr") return frame.idr;
  return true;
}

function displayOrder(frames) {
  const out = [];
  let gop = [];
  const flush = () => {
    gop.sort((a, b) => a.poc - b.poc || a.index - b.index);
    gop.forEach((frame) => out.push(frame));
    gop = [];
  };
  frames.forEach((frame) => {
    if (frame.idr && gop.length > 0) flush();
    gop.push(frame);
  });
  flush();
  return out;
}

function orderedFrames() {
  return state.order === "display" ? displayOrder(state.frames) : state.frames.slice();
}

function sameNode(a, b) {
  if (!a || !b) return false;
  return a.offset === b.offset && a.bytes === b.bytes && a.name === b.name && a.frame === b.frame;
}

function drawChart() {
  const frames = state.view;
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
  state.frames.forEach((frame) => {
    if (frame.bytes > maxBytes) maxBytes = frame.bytes;
  });
  frames.forEach((frame, index) => {
    const height = Math.max(2, (frame.bytes / maxBytes) * (chartHeight - 8));
    const y = chartHeight - height;
    ctx.fillStyle = { I: "#e15a4a", P: "#4c8dff", B: "#3cba7a" }[frame.type] || "#8b95a3";
    ctx.fillRect(index * stride, y, barWidth, height);
    if (frame.index === state.selected) {
      ctx.strokeStyle = "#f5d76e";
      ctx.lineWidth = 1;
      ctx.strokeRect(index * stride + 0.5, y + 0.5, barWidth - 1, height - 1);
    }
  });
}

function rebuildView() {
  state.view = orderedFrames().filter((frame) => accept(frame, state.filter));
  drawChart();
}

function renderSummary(source, frames) {
  let countI = 0;
  let countP = 0;
  let countB = 0;
  let byteSum = 0;
  let qpMin = null;
  let qpMax = null;
  frames.forEach((frame) => {
    if (frame.type === "I") countI += 1;
    else if (frame.type === "B") countB += 1;
    else countP += 1;
    byteSum += frame.bytes;
    if (qpMin == null || frame.qp < qpMin) qpMin = frame.qp;
    if (qpMax == null || frame.qp > qpMax) qpMax = frame.qp;
  });
  state.summaryRows = [
    ["档次", source.profile || "未知"],
    ["等级", source.level || "未知"],
    ["色度", source.chroma || "未知"],
    ["分辨率", source.width + "×" + source.height],
    ["帧率", showNumber(source.frameRate)],
    ["时长", showDuration(frames.length, source.frameRate)],
    ["总帧数", String(frames.length)],
    ["I 帧", String(countI)],
    ["P 帧", String(countP)],
    ["B 帧", String(countB)],
    ["平均帧大小", (frames.length ? Math.floor(byteSum / frames.length) : 0) + " 字节"],
    ["QP 最小", showNumber(qpMin)],
    ["QP 最大", showNumber(qpMax)]
  ];
  fillFacts(summaryNode, state.summaryRows);
}

function renderTree() {
  treeNode.replaceChildren();
  state.nodes.forEach((node) => {
    const details = document.createElement("details");
    const summary = document.createElement("summary");
    summary.textContent = node.name + "  偏移 " + node.offset + "  " + node.bytes + " 字节";
    if (sameNode(node, state.activeNode)) {
      summary.classList.add("selected");
      details.open = true;
    }
    summary.addEventListener("click", () => selectNode(node));
    details.append(summary);
    if (node.children && node.children.length > 0) {
      const list = document.createElement("ul");
      node.children.forEach((child) => {
        const item = document.createElement("li");
        item.textContent = child.name + "：" + child.value;
        list.append(item);
      });
      details.append(list);
    }
    treeNode.append(details);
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

async function loadHex(target, ticket) {
  const shown = Math.min(target.bytes, hexLimit);
  hexNote.textContent = shown < target.bytes
    ? "共 " + target.bytes + " 字节，这里显示前 " + shown + " 字节"
    : "共 " + target.bytes + " 字节";
  hexNode.textContent = "";
  if (shown === 0) return;
  const response = await fetch("/api/bytes?offset=" + target.offset + "&length=" + shown);
  if (ticket !== state.generation) return;
  if (!response.ok) {
    const data = await response.json();
    throw new Error(data.error || "无法读取这段字节");
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (ticket !== state.generation) return;
  hexNode.textContent = formatHex(bytes, target.offset);
}

function clearBlocks() {
  state.blocks = null;
  state.blockTicket += 1;
  state.pictureTicket += 1;
  state.yuv = null;
  state.yuvW = 0;
  state.yuvH = 0;
  picture.hidden = true;
  pictureNote.textContent = "";
  blockNode.replaceChildren();
}

function blockAt(x, y) {
  if (!state.blocks || !Array.isArray(state.blocks.blocks)) return null;
  return state.blocks.blocks.find((item) => item.x === x && item.y === y) || null;
}

function modeText(part) {
  if (part.w === 16 && part.h === 16) return "16×16";
  if (part.w === 16 && part.h === 8) return "16×8";
  if (part.w === 8 && part.h === 16) return "8×16";
  if (part.w === 8 && part.h === 8) return "8×8";
  if (part.w === 8 && part.h === 4) return "8×4";
  if (part.w === 4 && part.h === 8) return "4×8";
  if (part.w === 4 && part.h === 4) return "4×4";
  return part.w + "×" + part.h;
}

function fillBlock(block) {
  if (!block) {
    blockNode.replaceChildren();
    return;
  }
  const parts = Array.isArray(block.parts) ? block.parts : [];
  const shapes = [];
  parts.forEach((part) => {
    const name = modeText(part);
    if (shapes.indexOf(name) < 0) shapes.push(name);
  });
  const rows = [
    ["位置", block.x + ", " + block.y],
    ["slice", String(block.slice)],
    ["划分", shapes.join("、") || "16×16"],
    ["预测方式", block.pred || ""]
  ];
  if (block.intra) {
    rows.push(["帧内模式", block.intra]);
  } else {
    const vectors = [];
    parts.forEach((part) => {
      (part.refs || []).forEach((ref) => {
        const list = ref.list === 1 ? "L1" : "L0";
        vectors.push(list + " 索引 " + ref.index + "：" + ref.mvx + ", " + ref.mvy);
      });
    });
    rows.push(["参考索引与矢量", vectors.join("；") || "无"]);
  }
  rows.push(["是否编码", block.coded ? "是" : "否"]);
  rows.push(["变换", block.transform || "4×4"]);
  fillFacts(blockNode, rows);
}

function pictureGrid() {
  const data = state.blocks;
  const blocks = data && data.blocks ? data.blocks : [];
  let cols = Math.max(1, Math.ceil((data.width || 16) / 16));
  let rows = Math.max(1, Math.ceil((data.height || 16) / 16));
  blocks.forEach((block) => {
    cols = Math.max(cols, block.x + 1);
    rows = Math.max(rows, block.y + 1);
  });
  const cell = Math.max(8, Math.min(96, Math.floor(640 / cols)));
  return { cols, rows, cell };
}

function pictureScale() {
  return pictureGrid().cell / 16;
}

function clipByte(value) {
  if (value < 0) return 0;
  if (value > 255) return 255;
  return value;
}

function fillImage(rgba, yuv, w, h, full, component) {
  const ySize = w * h;
  const cw = w >> 1;
  const uBase = ySize;
  const vBase = ySize + cw * (h >> 1);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const Y = yuv[y * w + x];
      const U = yuv[uBase + (y >> 1) * cw + (x >> 1)];
      const V = yuv[vBase + (y >> 1) * cw + (x >> 1)];
      let r;
      let g;
      let b;
      if (component === "y") {
        const gray = full ? Y : clipByte(Math.round((Y - 16) * 255 / 219));
        r = gray;
        g = gray;
        b = gray;
      } else if (component === "u" || component === "v") {
        const gray = component === "u" ? U : V;
        r = gray;
        g = gray;
        b = gray;
      } else if (full) {
        const d = U - 128;
        const e = V - 128;
        r = clipByte(Y + ((1436 * e) >> 10));
        g = clipByte(Y - ((352 * d) >> 10) - ((731 * e) >> 10));
        b = clipByte(Y + ((1815 * d) >> 10));
      } else {
        const c = Y - 16;
        const d = U - 128;
        const e = V - 128;
        r = clipByte((298 * c + 409 * e + 128) >> 8);
        g = clipByte((298 * c - 100 * d - 208 * e + 128) >> 8);
        b = clipByte((298 * c + 516 * d + 128) >> 8);
      }
      const i = (y * w + x) * 4;
      rgba[i] = r;
      rgba[i + 1] = g;
      rgba[i + 2] = b;
      rgba[i + 3] = 255;
    }
  }
}

function drawPicture() {
  const data = state.blocks;
  const hasImage = state.yuv && state.yuvW > 0 && state.yuvH > 0;
  if (!data || !data.width || !data.height || (data.cabac && !hasImage)) {
    picture.hidden = true;
    return;
  }
  const grid = pictureGrid();
  const scale = grid.cell / 16;
  const width = grid.cols * grid.cell;
  const height = grid.rows * grid.cell;
  picture.width = width;
  picture.height = height;
  picture.hidden = false;
  const ctx = picture.getContext("2d");
  ctx.clearRect(0, 0, width, height);
  ctx.fillStyle = "#14181e";
  ctx.fillRect(0, 0, width, height);
  if (hasImage) {
    const off = document.createElement("canvas");
    off.width = state.yuvW;
    off.height = state.yuvH;
    const offCtx = off.getContext("2d");
    const image = offCtx.createImageData(state.yuvW, state.yuvH);
    fillImage(image.data, state.yuv, state.yuvW, state.yuvH, state.fullRange, state.component);
    offCtx.putImageData(image, 0, 0);
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(off, 0, 0, width, height);
  }
  const blocks = !data.cabac && !hasImage ? (data.blocks || []) : [];
  blocks.forEach((block) => {
    const x = block.x * grid.cell;
    const y = block.y * grid.cell;
    ctx.fillStyle = block.pred === "帧内" || block.pred === "PCM" ? "#e15a4a" : (block.pred === "跳过" ? "#3a4454" : "#4c8dff");
    ctx.fillRect(x, y, grid.cell, grid.cell);
  });
  if (state.viewName !== "decoded" || data.cabac) {
    const chosen = blockAt(state.blockX, state.blockY);
    if (chosen) {
      ctx.strokeStyle = "#f5d76e";
      ctx.lineWidth = 2;
      ctx.strokeRect(chosen.x * grid.cell + 1.5, chosen.y * grid.cell + 1.5, grid.cell - 3, grid.cell - 3);
    }
    return;
  }
  const overlay = data.blocks || [];
  if (!hasImage) {
    ctx.lineWidth = 1;
    overlay.forEach((block) => {
      ctx.strokeStyle = "#1a1f27";
      ctx.strokeRect(block.x * grid.cell + 0.5, block.y * grid.cell + 0.5, grid.cell - 1, grid.cell - 1);
    });
  }
  ctx.lineWidth = 1;
  overlay.forEach((block) => {
    const x = block.x * grid.cell;
    const y = block.y * grid.cell;
    (block.parts || []).forEach((part) => {
      if (part.w >= 16 && part.h >= 16) return;
      ctx.strokeStyle = "rgba(255,255,255,0.45)";
      ctx.strokeRect(x + part.x * scale + 0.5, y + part.y * scale + 0.5, part.w * scale - 1, part.h * scale - 1);
    });
  });
  ctx.lineWidth = 2;
  ctx.strokeStyle = "#f4f7fb";
  overlay.forEach((block) => {
    const x = block.x * grid.cell;
    const y = block.y * grid.cell;
    const left = blockAt(block.x - 1, block.y);
    const above = blockAt(block.x, block.y - 1);
    ctx.beginPath();
    if (!left || left.slice !== block.slice) {
      ctx.moveTo(x + 1, y);
      ctx.lineTo(x + 1, y + grid.cell);
    }
    if (!above || above.slice !== block.slice) {
      ctx.moveTo(x, y + 1);
      ctx.lineTo(x + grid.cell, y + 1);
    }
    ctx.stroke();
  });
  ctx.strokeStyle = "#f5d76e";
  overlay.forEach((block) => {
    (block.parts || []).forEach((part) => {
      (part.refs || []).forEach((ref) => {
        const sx = (block.x * 16 + part.x + part.w / 2) * scale;
        const sy = (block.y * 16 + part.y + part.h / 2) * scale;
        const ex = sx + ref.mvx * scale / 4;
        const ey = sy + ref.mvy * scale / 4;
        ctx.beginPath();
        ctx.moveTo(sx, sy);
        ctx.lineTo(ex, ey);
        ctx.stroke();
      });
    });
  });
  const chosen = blockAt(state.blockX, state.blockY);
  if (chosen) {
    ctx.strokeStyle = "#f5d76e";
    ctx.lineWidth = 2;
    ctx.strokeRect(chosen.x * grid.cell + 1.5, chosen.y * grid.cell + 1.5, grid.cell - 3, grid.cell - 3);
  }
}

function frameQuery(streamIndex) {
  let url = "/api/frame?index=" + streamIndex;
  if (state.spanOn) url += "&from=" + state.spanFrom + "&count=" + state.spanCount;
  return url;
}

async function loadPicture(streamIndex) {
  const ticket = ++state.pictureTicket;
  const response = await fetch(frameQuery(streamIndex) + "&view=" + state.viewName);
  if (ticket !== state.pictureTicket) return false;
  if (!response.ok) {
    const data = await response.json();
    throw new Error(data.error || "没有这一帧");
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (ticket !== state.pictureTicket) return false;
  state.yuv = bytes;
  state.yuvW = Number(response.headers.get("X-Width")) || 0;
  state.yuvH = Number(response.headers.get("X-Height")) || 0;
  state.fullRange = response.headers.get("X-Full-Range") === "1";
  return true;
}

async function loadBlocks(streamIndex) {
  const ticket = ++state.blockTicket;
  const picturePromise = loadPicture(streamIndex);
  const response = await fetch(frameQuery(streamIndex));
  if (ticket !== state.blockTicket) return;
  if (!response.ok) {
    const data = await response.json();
    throw new Error(data.error || "没有这一帧");
  }
  const data = await response.json();
  if (ticket !== state.blockTicket) return;
  state.blocks = data;
  if (data.cabac) {
    pictureNote.textContent = "这一帧使用 CABAC，块级信息尚未解析";
    blockNode.replaceChildren();
  } else {
    pictureNote.textContent = "";
    const first = (data.blocks || [])[0];
    state.blockX = first ? first.x : 0;
    state.blockY = first ? first.y : 0;
    fillBlock(first || null);
  }
  await picturePromise;
  if (ticket !== state.blockTicket) return;
  drawPicture();
}

function selectStreamFrame(streamIndex, keepNode) {
  showMessage("");
  if (!keepNode) state.activeNode = null;
  state.selected = streamIndex;
  const frame = state.frames.find((item) => item.index === streamIndex);
  drawChart();
  const viewIndex = state.view.findIndex((item) => item.index === streamIndex);
  if (viewIndex >= 0) {
    chartScroll.scrollLeft = Math.max(0, viewIndex * stride - 24);
  }
  if (!frame) {
    state.frameRows = [];
    frameNode.replaceChildren();
    clearBlocks();
    renderTree();
    return;
  }
  state.frameRows = [
    ["帧号", String(frame.index)],
    ["类型", typeName(frame)],
    ["字节数", String(frame.bytes)],
    ["偏移", String(frame.offset)],
    ["POC", String(frame.poc)],
    ["QP", String(frame.qp)],
    ["slice 数", String(frame.sliceCount)]
  ];
  fillFacts(frameNode, state.frameRows);
  renderTree();
  if (!keepNode) {
    const ticket = state.generation;
    loadHex(frame, ticket).catch((error) => {
      if (ticket !== state.generation) return;
      showMessage(error.message || "无法读取这段字节");
    });
  }
  loadBlocks(streamIndex).catch((error) => {
    if (state.selected !== streamIndex) return;
    showMessage(error.message || "没有这一帧");
    clearBlocks();
  });
}

function selectNode(node) {
  showMessage("");
  state.activeNode = node;
  if (node.frame != null) {
    const frame = state.frames.find((item) => item.index === node.frame);
    if (frame && !accept(frame, state.filter)) {
      state.filter = "all";
      filterInput.value = "all";
      rebuildView();
    }
    selectStreamFrame(node.frame, true);
  } else {
    renderTree();
  }
  const ticket = state.generation;
  loadHex(node, ticket).catch((error) => {
    if (ticket !== state.generation) return;
    showMessage(error.message || "无法读取这段字节");
  });
}

function moveVisible(step) {
  if (state.view.length === 0) {
    showMessage("没有帧");
    return;
  }
  showMessage("");
  if (step === 0) {
    selectStreamFrame(state.view[0].index, false);
    return;
  }
  if (step === 2) {
    selectStreamFrame(state.view[state.view.length - 1].index, false);
    return;
  }
  let pos = state.view.findIndex((frame) => frame.index === state.selected);
  if (pos < 0) pos = step < 0 ? state.view.length : -1;
  const next = pos + step;
  if (next < 0 || next >= state.view.length) {
    showMessage(step < 0 ? "没有更早的这一类帧" : "没有更后的这一类帧");
    return;
  }
  selectStreamFrame(state.view[next].index, false);
}

function matchesKind(frame, kind) {
  if (kind === "idr") return frame.idr;
  return frame.type === kind;
}

function jumpKind(kind, dir) {
  const ordered = orderedFrames();
  let pos = ordered.findIndex((frame) => frame.index === state.selected);
  if (pos < 0) pos = dir < 0 ? ordered.length : -1;
  let found = null;
  if (dir < 0) {
    for (let i = pos - 1; i >= 0; i -= 1) {
      if (matchesKind(ordered[i], kind)) {
        found = ordered[i];
        break;
      }
    }
  } else {
    for (let i = pos + 1; i < ordered.length; i += 1) {
      if (matchesKind(ordered[i], kind)) {
        found = ordered[i];
        break;
      }
    }
  }
  if (!found) {
    showMessage(dir < 0 ? "没有更早的这一类帧" : "没有更后的这一类帧");
    return;
  }
  showMessage("");
  if (!accept(found, state.filter)) {
    state.filter = "all";
    filterInput.value = "all";
    rebuildView();
  }
  selectStreamFrame(found.index, false);
}

function readInteger(id) {
  const text = document.querySelector(id).value.trim();
  if (!/^\d+$/.test(text)) return null;
  return Number(text);
}

function jumpToIndex() {
  const index = readInteger("#jump-index");
  const frame = index == null ? null : state.frames.find((item) => item.index === index);
  if (!frame) {
    showMessage("没有这一帧");
    return;
  }
  showMessage("");
  if (!accept(frame, state.filter)) {
    state.filter = "all";
    filterInput.value = "all";
    rebuildView();
  }
  selectStreamFrame(frame.index, false);
}

function jumpToOffset() {
  const offset = readInteger("#jump-offset");
  const frame = offset == null ? null : state.frames.find((item) => offset >= item.offset && offset < item.offset + item.bytes);
  if (!frame) {
    showMessage("这个偏移不在任何一帧里");
    return;
  }
  showMessage("");
  if (!accept(frame, state.filter)) {
    state.filter = "all";
    filterInput.value = "all";
    rebuildView();
  }
  selectStreamFrame(frame.index, false);
}

function applyFrameRange() {
  if (!state.source) {
    showMessage("请先打开文件");
    return;
  }
  const from = readInteger("#range-from");
  const to = readInteger("#range-to");
  if (from == null || to == null || from > to) {
    showMessage("没有这一帧");
    return;
  }
  const frames = state.source.frames.filter((frame) => frame.index >= from && frame.index <= to);
  if (frames.length === 0) {
    showMessage("没有这一帧");
    return;
  }
  showMessage("");
  state.filter = "all";
  filterInput.value = "all";
  state.frames = frames;
  state.nodes = state.source.nodes.filter((node) => node.frame == null || (node.frame >= from && node.frame <= to));
  state.activeNode = null;
  renderSummary(state.source, state.frames);
  rebuildView();
  renderTree();
  selectStreamFrame(state.view[0].index, false);
}

function resetRange() {
  if (!state.source) {
    showMessage("请先打开文件");
    return;
  }
  showMessage("");
  state.frames = state.source.frames.slice();
  state.nodes = state.source.nodes.slice();
  state.activeNode = null;
  renderSummary(state.source, state.frames);
  rebuildView();
  renderTree();
  if (state.view.length > 0) selectStreamFrame(state.view[0].index, false);
}

async function analyzeBytes() {
  if (!state.source) {
    showMessage("请先打开文件");
    return;
  }
  if (/\.(mp4|m4v)$/i.test(state.name)) {
    showMessage("MP4 请按帧范围分析");
    return;
  }
  const from = readInteger("#byte-from");
  const count = readInteger("#byte-count");
  if (from == null || count == null) {
    showMessage("码流提前结束");
    return;
  }
  const ticket = ++state.generation;
  showMessage("");
  const response = await fetch("/api/index?from=" + from + "&count=" + count);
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
    return;
  }
  const data = await response.json();
  if (ticket !== state.generation) return;
  state.spanOn = true;
  state.spanFrom = from;
  state.spanCount = count;
  showStream(data);
}

function downloadBytes(filename, bytes) {
  const blob = new Blob([bytes], { type: "application/octet-stream" });
  const link = document.createElement("a");
  link.href = URL.createObjectURL(blob);
  link.download = filename;
  link.click();
  URL.revokeObjectURL(link.href);
}

function download(filename, rows) {
  const text = rows.map((row) => row[0] + "：" + row[1]).join("\n") + "\n";
  const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
  const link = document.createElement("a");
  link.href = URL.createObjectURL(blob);
  link.download = filename;
  link.click();
  URL.revokeObjectURL(link.href);
}

function clearView() {
  state.source = null;
  state.frames = [];
  state.nodes = [];
  state.view = [];
  state.selected = -1;
  state.activeNode = null;
  state.summaryRows = [];
  state.frameRows = [];
  summaryNode.replaceChildren();
  frameNode.replaceChildren();
  treeNode.replaceChildren();
  hexNode.textContent = "";
  hexNote.textContent = "";
  tip.hidden = true;
  clearBlocks();
  drawChart();
}

function showStream(data) {
  state.source = data;
  state.frames = Array.isArray(data.frames) ? data.frames.slice() : [];
  state.nodes = Array.isArray(data.nodes) ? data.nodes.slice() : [];
  state.order = "stream";
  state.filter = "all";
  state.activeNode = null;
  orderInput.value = "stream";
  filterInput.value = "all";
  renderSummary(data, state.frames);
  rebuildView();
  renderTree();
  if (state.view.length === 0) {
    state.selected = -1;
    state.frameRows = [];
    frameNode.replaceChildren();
    hexNode.textContent = "";
    hexNote.textContent = "";
    clearBlocks();
    return;
  }
  selectStreamFrame(state.view[0].index, false);
}

async function openBuffer(buffer, name) {
  const ticket = ++state.generation;
  showMessage("");
  state.spanOn = false;
  state.name = name;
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

picture.addEventListener("click", (event) => {
  if (!state.blocks || state.blocks.cabac) return;
  showMessage("");
  const rect = picture.getBoundingClientRect();
  const scale = pictureScale();
  const x = Math.floor((event.clientX - rect.left) / (16 * scale));
  const y = Math.floor((event.clientY - rect.top) / (16 * scale));
  const block = blockAt(x, y);
  if (!block) return;
  state.blockX = x;
  state.blockY = y;
  fillBlock(block);
  drawPicture();
});

window.addEventListener("resize", () => {
  if (state.view.length > 0) drawChart();
  if (state.blocks) drawPicture();
});
