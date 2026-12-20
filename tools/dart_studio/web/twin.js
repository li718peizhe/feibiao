(function () {
  class EmbeddedTwinController {
    constructor(sendFn) {
      this.sendFn = sendFn;
      this.img = document.getElementById("twinStream");
      this.placeholder = document.getElementById("twinPlaceholder");
      this.hudPose = document.getElementById("twinHudPose");
      this.hudState = document.getElementById("twinHudState");
      this.paused = false;
      this.wireframe = false;
      this.activePreset = "近景";
      this.dragging = false;
      this.dragMode = "rotate";
      this.lastX = 0;
      this.lastY = 0;
      this.accumDx = 0;
      this.accumDy = 0;
      this.lastSendAt = 0;
      this.lastTelemetryAt = 0;
      this._bindEvents();
      this._syncPresetButtons();
    }

    startStream() {
      if (!this.img) return;
      this._setStreamVisible(false, "正在连接 MuJoCo 离屏渲染流...");
      const probe = new Image();
      probe.onload = () => { this.img.src = `/api/twin/stream.mjpg?t=${Date.now()}`; };
      probe.onerror = () => {
        const panel = this.img.closest(".twin-panel") || this.img.parentElement;
        if (panel) panel.classList.add("twin-unavailable");
        this._setStreamVisible(false, "本机未安装 MuJoCo / simulation，3D 孪生已禁用（相机画面不受影响）");
      };
      probe.src = `/api/twin/frame?t=${Date.now()}`;
    }

    stopStream() {
      if (!this.img) return;
      this.img.removeAttribute("src");
      this._setStreamVisible(false, "3D 渲染流已停止");
    }

    _setStreamVisible(ok, msg) {
      if (this.img) this.img.classList.toggle("hidden", !ok);
      if (this.placeholder) {
        this.placeholder.classList.toggle("hidden", ok);
        if (msg) {
          const textEl = this.placeholder.querySelector("span");
          if (textEl) textEl.textContent = msg;
        }
      }
    }

    _syncPresetButtons() {
      document.querySelectorAll("[data-twin-preset]").forEach((btn) => {
        btn.classList.toggle("active", btn.getAttribute("data-twin-preset") === this.activePreset);
      });
    }

    setPreset(name) {
      this.activePreset = name;
      this._syncPresetButtons();
      this.sendFn({ action: "twin_camera", op: "preset", name });
    }

    resetCamera() {
      this.activePreset = "近景";
      this._syncPresetButtons();
      this.sendFn({ action: "twin_camera", op: "reset" });
    }

    togglePause() {
      this.paused = !this.paused;
      this.sendFn({ action: "twin_options", paused: this.paused });
      const btn = document.getElementById("btnTwinPause");
      if (btn) {
        btn.textContent = this.paused ? "恢复" : "暂停";
        btn.classList.toggle("active", this.paused);
      }
    }

    toggleWireframe() {
      this.wireframe = !this.wireframe;
      this.sendFn({ action: "twin_options", wireframe: this.wireframe });
      const btn = document.getElementById("btnTwinWire");
      if (btn) btn.classList.toggle("active", this.wireframe);
    }

    updateOverlay(d) {
      const now = performance.now();
      const dt = this.lastTelemetryAt > 0 ? Math.round(now - this.lastTelemetryAt) : 0;
      this.lastTelemetryAt = now;
      if (this.hudPose) {
        const sl = 0.5 * (d.slider_l_pos + d.slider_r_pos);
        this.hudPose.textContent =
          `SL ${(sl * 1000).toFixed(1)}mm  ·  PI ${(d.pitch_pos * 1000).toFixed(1)}mm  ·  YAW ${d.yaw_pos.toFixed(2)}rad  ·  Δt ${dt}ms`;
      }
      if (this.hudState) {
        const latched = d.latch_state === 1;
        const hold = (d.safety_flags & 1) !== 0;
        const tags = [];
        if (latched) tags.push("LATCHED");
        if (hold) tags.push("HOLD!");
        this.hudState.textContent = tags.length ? tags.join(" · ") : "IDLE";
        this.hudState.className = "twin-hud-badge " + (hold ? "warn" : latched ? "ok" : "");
      }
    }

    _bindEvents() {
      if (!this.img) return;
      this.img.addEventListener("load", () => {
        this._setStreamVisible(true);
      });
      this.img.addEventListener("error", () => {
        this._setStreamVisible(false, "3D 渲染流暂不可用（请确认后端运行中）");
      });
      this.img.addEventListener("contextmenu", (e) => e.preventDefault());
      this.img.addEventListener("pointerdown", (e) => {
        this.dragging = true;
        this.dragMode = e.button === 2 ? "pan" : "rotate";
        this.lastX = e.clientX;
        this.lastY = e.clientY;
        this.accumDx = 0;
        this.accumDy = 0;
        this.img.setPointerCapture(e.pointerId);
      });
      this.img.addEventListener("pointermove", (e) => {
        if (!this.dragging) return;
        this.accumDx += e.clientX - this.lastX;
        this.accumDy += e.clientY - this.lastY;
        this.lastX = e.clientX;
        this.lastY = e.clientY;
        const now = performance.now();
        if (now - this.lastSendAt >= 33) {
          this._flushDrag();
        }
      });
      const endDrag = () => {
        if (!this.dragging) return;
        this.dragging = false;
        this._flushDrag();
      };
      this.img.addEventListener("pointerup", endDrag);
      this.img.addEventListener("pointercancel", endDrag);
      this.img.addEventListener("wheel", (e) => {
        e.preventDefault();
        this.sendFn({ action: "twin_camera", op: "zoom", delta: -e.deltaY });
      }, { passive: false });
      this.img.addEventListener("dblclick", () => this.resetCamera());
    }

    _flushDrag() {
      if (Math.abs(this.accumDx) < 0.5 && Math.abs(this.accumDy) < 0.5) return;
      this.sendFn({
        action: "twin_camera",
        op: "drag",
        mode: this.dragMode,
        dx: this.accumDx,
        dy: this.accumDy,
      });
      this.accumDx = 0;
      this.accumDy = 0;
      this.lastSendAt = performance.now();
    }
  }

  window.EmbeddedTwinController = EmbeddedTwinController;
})();
