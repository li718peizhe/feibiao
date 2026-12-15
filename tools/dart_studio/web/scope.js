(function () {
  const WINDOW_MS = 10000;

  function classifyDirection(samples, key, dir, deadband) {
    if (samples.length < 2) return 0;
    const latest = samples[samples.length - 1];
    const tEnd = latest.tMs;
    let ref = samples[0];
    for (let i = samples.length - 1; i >= 0; i--) {
      if (tEnd - samples[i].tMs >= 100) {
        ref = samples[i];
        break;
      }
    }
    const dt = (tEnd - ref.tMs) / 1000.0;
    if (dt < 0.02) return 0;
    const slope = ((latest.data[key] - ref.data[key]) * dir) / dt;
    if (slope > deadband) return 1;
    if (slope < -deadband) return -1;
    return 0;
  }

  function formatAxisVal(v, decimals) {
    if (Math.abs(v) < 1e-9) return "0";
    const d = Math.min(decimals, Math.abs(v) >= 100 ? 0 : Math.abs(v) >= 10 ? 1 : decimals);
    return v.toFixed(d);
  }

  class BidirectionalScope {
    constructor(configs) {
      this.configs = configs;
      this.samples = [];
      this.hoverRatio = null;
      this.paused = false;
      this.rafPending = false;
      this._resizeObserver = null;
      this._bindHover();
      this._bindResize();
      this._renderLegends(null);
      this.drawAll();
    }

    setConfigs(newConfigs) {
      this.configs = newConfigs;
      this._renderLegends(this.samples.length ? this.samples[this.samples.length - 1] : null);
      this.drawAll();
    }

    togglePause() {
      this.paused = !this.paused;
      return this.paused;
    }

    push(data) {
      if (this.paused) return;
      const now = performance.now();
      this.samples.push({ tMs: now, data });
      while (this.samples.length > 0 && now - this.samples[0].tMs > WINDOW_MS) {
        this.samples.shift();
      }
      this.scheduleDraw();
    }

    clear() {
      this.samples = [];
      this.hoverRatio = null;
      this._renderLegends(null);
      this.drawAll();
    }

    scheduleDraw() {
      if (this.rafPending) return;
      this.rafPending = true;
      requestAnimationFrame(() => {
        this.rafPending = false;
        this.drawAll();
      });
    }

    _bindHover() {
      const seen = new Set();
      this.configs.forEach((cfg) => {
        if (seen.has(cfg.canvasId)) return;
        seen.add(cfg.canvasId);
        const cvs = document.getElementById(cfg.canvasId);
        if (!cvs) return;
        cvs.addEventListener("mousemove", (e) => {
          const rect = cvs.getBoundingClientRect();
          const padL = 44;
          const padR = 10;
          const plotW = Math.max(1, rect.width - padL - padR);
          const ratio = Math.max(0, Math.min(1, (e.clientX - rect.left - padL) / plotW));
          this.hoverRatio = ratio;
          this.scheduleDraw();
        });
        cvs.addEventListener("mouseleave", () => {
          this.hoverRatio = null;
          this.scheduleDraw();
        });
      });
    }

    _bindResize() {
      if (typeof ResizeObserver === "undefined") {
        window.addEventListener("resize", () => this.scheduleDraw());
        return;
      }
      this._resizeObserver = new ResizeObserver(() => this.scheduleDraw());
      this.configs.forEach((cfg) => {
        const cvs = document.getElementById(cfg.canvasId);
        if (cvs && cvs.parentElement) {
          this._resizeObserver.observe(cvs.parentElement);
        }
      });
    }

    _syncCanvasSize(cvs) {
      const wrap = cvs.parentElement;
      if (!wrap) return { w: cvs.width, h: cvs.height, dpr: 1 };
      const rect = wrap.getBoundingClientRect();
      const w = Math.max(120, Math.floor(rect.width));
      const h = Math.max(80, Math.floor(rect.height));
      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      const targetW = Math.round(w * dpr);
      const targetH = Math.round(h * dpr);
      if (cvs.width !== targetW || cvs.height !== targetH) {
        cvs.width = targetW;
        cvs.height = targetH;
      }
      return { w, h, dpr };
    }

    _renderLegends(refSample) {
      this.configs.forEach((cfg) => {
        if (cfg.titleId && cfg.title) {
          const titleEl = document.getElementById(cfg.titleId);
          if (titleEl) titleEl.textContent = cfg.title;
        }
        if (!cfg.legendId) return;
        const leg = document.getElementById(cfg.legendId);
        if (!leg) return;
        const dec = cfg.decimals ?? 3;
        leg.innerHTML = cfg.series
          .map((s) => {
            const valStr = refSample
              ? (refSample.data[s.key] * (s.dir || 1)).toFixed(dec)
              : "--";
            const swatchStyle = s.dashed
              ? `border-color:${s.color}`
              : `background:${s.color}`;
            return `<span class="legend-item" style="color:${s.color}">
              <span class="legend-swatch ${s.dashed ? "dashed" : ""}" style="${swatchStyle}"></span>
              <span>${s.label}</span>
              <strong>${valStr}</strong>
            </span>`;
          })
          .join("");
      });
    }

    drawAll() {
      let refSample = this.samples.length ? this.samples[this.samples.length - 1] : null;
      if (refSample && this.hoverRatio !== null) {
        const tEnd = this.samples[this.samples.length - 1].tMs;
        const cursorT = tEnd - WINDOW_MS + this.hoverRatio * WINDOW_MS;
        let bestDist = Infinity;
        for (const pt of this.samples) {
          const dist = Math.abs(pt.tMs - cursorT);
          if (dist < bestDist) {
            bestDist = dist;
            refSample = pt;
          }
        }
      }
      this._renderLegends(refSample);
      this.configs.forEach((cfg) => this._drawOne(cfg, refSample));
    }

    _drawOne(cfg, refSample) {
      const cvs = document.getElementById(cfg.canvasId);
      const badge = document.getElementById(cfg.badgeId);
      if (!cvs) return;
      const wrap = cvs.parentElement;
      const rect = wrap ? wrap.getBoundingClientRect() : null;
      if (!rect || rect.width < 2 || rect.height < 2) return;
      const { w, h, dpr } = this._syncCanvasSize(cvs);
      const ctx = cvs.getContext("2d");
      ctx.save();
      ctx.scale(dpr, dpr);
      ctx.clearRect(0, 0, w, h);

      const padL = 44;
      const padR = 10;
      const padT = 10;
      const padB = 18;
      const plotW = Math.max(10, w - padL - padR);
      const plotH = Math.max(10, h - padT - padB);

      if (this.samples.length < 2) {
        const yMid = padT + plotH * 0.5;
        this._drawGrid(ctx, padL, padT, plotW, plotH, yMid, 0.5 * cfg.minSpan, -0.5 * cfg.minSpan, cfg.decimals ?? 2);
        this._drawZeroLine(ctx, padL, plotW, yMid);
        if (badge) {
          badge.textContent = "● 静止";
          badge.className = "dir-badge";
        }
        ctx.restore();
        return;
      }

      const primary = cfg.series[0];
      const dirState = classifyDirection(this.samples, primary.key, primary.dir || 1, cfg.deadband);
      if (badge) {
        if (dirState > 0) {
          badge.textContent = "▲ 向上";
          badge.className = "dir-badge up";
        } else if (dirState < 0) {
          badge.textContent = "▼ 向下";
          badge.className = "dir-badge down";
        } else {
          badge.textContent = "● 静止";
          badge.className = "dir-badge";
        }
      }

      let mn = 0;
      let mx = 0;
      for (const s of cfg.series) {
        const dSign = s.dir || 1;
        for (const pt of this.samples) {
          const v = pt.data[s.key] * dSign;
          if (v < mn) mn = v;
          if (v > mx) mx = v;
        }
      }
      if (mx - mn < cfg.minSpan) {
        const half = cfg.minSpan * 0.5;
        mx = Math.max(mx, half);
        mn = Math.min(mn, -half);
      } else {
        const margin = (mx - mn) * 0.1;
        mx += margin;
        mn -= margin;
        if (mx < 0) mx = 0;
        if (mn > 0) mn = 0;
      }

      const tEnd = this.samples[this.samples.length - 1].tMs;
      const tStart = tEnd - WINDOW_MS;
      const mapX = (tMs) => padL + ((tMs - tStart) / WINDOW_MS) * plotW;
      const mapY = (val) => padT + plotH - ((val - mn) / (mx - mn)) * plotH;
      const yZero = mapY(0);

      this._drawGrid(ctx, padL, padT, plotW, plotH, yZero, mx, mn, cfg.decimals ?? 2);

      // 主通道相对 y=0 零基线精确过零渐变填充：上方翡翠绿，下方琥珀橙
      const upGrad = ctx.createLinearGradient(0, padT, 0, yZero);
      upGrad.addColorStop(0, "rgba(16, 185, 129, 0.28)");
      upGrad.addColorStop(1, "rgba(16, 185, 129, 0.03)");

      const downGrad = ctx.createLinearGradient(0, yZero, 0, padT + plotH);
      downGrad.addColorStop(0, "rgba(249, 115, 22, 0.03)");
      downGrad.addColorStop(1, "rgba(249, 115, 22, 0.28)");

      const dSign0 = primary.dir || 1;
      for (let i = 1; i < this.samples.length; i++) {
        const p0 = this.samples[i - 1];
        const p1 = this.samples[i];
        const x0 = mapX(p0.tMs);
        const x1 = mapX(p1.tMs);
        const v0 = p0.data[primary.key] * dSign0;
        const v1 = p1.data[primary.key] * dSign0;
        const y0 = mapY(v0);
        const y1 = mapY(v1);

        if ((v0 >= 0 && v1 >= 0) || (v0 <= 0 && v1 <= 0)) {
          ctx.fillStyle = (v0 + v1) >= 0 ? upGrad : downGrad;
          ctx.beginPath();
          ctx.moveTo(x0, yZero);
          ctx.lineTo(x0, y0);
          ctx.lineTo(x1, y1);
          ctx.lineTo(x1, yZero);
          ctx.closePath();
          ctx.fill();
        } else {
          // 精确求零交叉点，避免跨零线斜切错色
          const frac = v0 / (v0 - v1);
          const xCross = x0 + frac * (x1 - x0);

          ctx.fillStyle = v0 >= 0 ? upGrad : downGrad;
          ctx.beginPath();
          ctx.moveTo(x0, yZero);
          ctx.lineTo(x0, y0);
          ctx.lineTo(xCross, yZero);
          ctx.closePath();
          ctx.fill();

          ctx.fillStyle = v1 >= 0 ? upGrad : downGrad;
          ctx.beginPath();
          ctx.moveTo(xCross, yZero);
          ctx.lineTo(x1, y1);
          ctx.lineTo(x1, yZero);
          ctx.closePath();
          ctx.fill();
        }
      }

      this._drawZeroLine(ctx, padL, plotW, yZero);

      // 绘制各通道曲线
      ctx.lineJoin = "round";
      ctx.lineCap = "round";
      cfg.series.forEach((s) => {
        const dSign = s.dir || 1;
        ctx.strokeStyle = s.color;
        ctx.lineWidth = s.width || 1.7;
        ctx.setLineDash(s.dashed ? [5, 3] : []);
        ctx.beginPath();
        this.samples.forEach((pt, idx) => {
          const x = mapX(pt.tMs);
          const y = mapY(pt.data[s.key] * dSign);
          if (idx === 0) ctx.moveTo(x, y);
          else ctx.lineTo(x, y);
        });
        ctx.stroke();
      });
      ctx.setLineDash([]);

      // 悬停同步游标与高亮点
      if (this.hoverRatio !== null) {
        const cx = padL + this.hoverRatio * plotW;
        ctx.strokeStyle = "rgba(148, 163, 184, 0.55)";
        ctx.lineWidth = 1;
        ctx.setLineDash([3, 3]);
        ctx.beginPath();
        ctx.moveTo(cx, padT);
        ctx.lineTo(cx, padT + plotH);
        ctx.stroke();
        ctx.setLineDash([]);
      }

      if (refSample) {
        const rx = mapX(refSample.tMs);
        cfg.series.forEach((s) => {
          const ry = mapY(refSample.data[s.key] * (s.dir || 1));
          ctx.fillStyle = s.color;
          ctx.beginPath();
          ctx.arc(rx, ry, 3, 0, Math.PI * 2);
          ctx.fill();
          ctx.strokeStyle = "#080c11";
          ctx.lineWidth = 1.2;
          ctx.stroke();
        });
      }

      ctx.restore();
    }

    _drawGrid(ctx, padL, padT, plotW, plotH, yZero, mx, mn, decimals) {
      // 柔和网格线
      ctx.strokeStyle = "rgba(45, 62, 84, 0.35)";
      ctx.lineWidth = 1;

      const hLines = [padT, padT + plotH * 0.25, padT + plotH * 0.5, padT + plotH * 0.75, padT + plotH];
      ctx.beginPath();
      hLines.forEach((y) => {
        const yy = Math.round(y) + 0.5;
        ctx.moveTo(padL, yy);
        ctx.lineTo(padL + plotW, yy);
      });
      [0, 0.25, 0.5, 0.75, 1].forEach((f) => {
        const xx = Math.round(padL + f * plotW) + 0.5;
        ctx.moveTo(xx, padT);
        ctx.lineTo(xx, padT + plotH);
      });
      ctx.stroke();

      // Y 轴刻度标签
      ctx.font = "10px Consolas, monospace";
      ctx.fillStyle = "#64748b";
      ctx.textAlign = "right";
      ctx.textBaseline = "middle";
      ctx.fillText(formatAxisVal(mx, decimals), padL - 5, padT + 4);
      ctx.fillText(formatAxisVal(mn, decimals), padL - 5, padT + plotH - 3);
      if (yZero > padT + 14 && yZero < padT + plotH - 14) {
        ctx.fillStyle = "#94a3b8";
        ctx.fillText("0", padL - 5, yZero);
      }

      // X 轴时间刻度
      ctx.fillStyle = "#475569";
      ctx.textBaseline = "top";
      ctx.textAlign = "left";
      ctx.fillText("-10s", padL, padT + plotH + 4);
      ctx.textAlign = "center";
      ctx.fillText("-5s", padL + plotW * 0.5, padT + plotH + 4);
      ctx.textAlign = "right";
      ctx.fillText("0s", padL + plotW, padT + plotH + 4);
    }

    _drawZeroLine(ctx, padL, plotW, yZero) {
      const yy = Math.round(yZero) + 0.5;
      ctx.strokeStyle = "rgba(148, 163, 184, 0.5)";
      ctx.lineWidth = 1;
      ctx.setLineDash([5, 4]);
      ctx.beginPath();
      ctx.moveTo(padL, yy);
      ctx.lineTo(padL + plotW, yy);
      ctx.stroke();
      ctx.setLineDash([]);
    }
  }

  window.BidirectionalScope = BidirectionalScope;
})();
