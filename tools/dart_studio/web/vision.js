(function () {
  class VisionViewController {
    constructor() {
      this.img = document.getElementById("visionStream");
      this.placeholder = document.getElementById("visionPlaceholder");
      this.frozen = false;
      this.startedAt = 0;
      this.frameCounter = 0;
      this.fpsAt = 0;
      this._bindEvents();
    }

    startStream() {
      if (!this.img || this.frozen) return;
      this._setVisible(false);
      this.startedAt = Date.now();
      this.img.src = `/api/vision/stream.mjpg?t=${Date.now()}`;
    }

    reconnect() {
      this.frozen = false;
      if (this.img) this.img.removeAttribute("src");
      setTimeout(() => this.startStream(), 120);
    }

    toggleFreeze() {
      this.frozen = !this.frozen;
      const btn = document.getElementById("btnVisionFreeze");
      if (btn) {
        btn.textContent = this.frozen ? "恢复" : "冻结";
        btn.classList.toggle("active", this.frozen);
      }
      if (this.frozen) {
        // 冻结：断开 MJPEG 长连接，保留最后一帧
        if (this.img) this.img.removeAttribute("src");
      } else {
        this.startStream();
      }
    }

    _setVisible(ok) {
      if (this.img) this.img.classList.toggle("hidden", !ok);
      if (this.placeholder) this.placeholder.classList.toggle("hidden", ok);
    }

    _bindEvents() {
      if (!this.img) return;
      this.img.addEventListener("load", () => {
        this._setVisible(true);
        const now = performance.now();
        this.frameCounter += 1;
        if (!this.fpsAt) {
          this.fpsAt = now;
          return;
        }
        if (now - this.fpsAt >= 1000) {
          const fps = (this.frameCounter * 1000) / (now - this.fpsAt);
          const pill = document.getElementById("visFpsPill");
          if (pill) pill.textContent = `${fps.toFixed(1)} fps`;
          this.frameCounter = 0;
          this.fpsAt = now;
        }
      });
      this.img.addEventListener("error", () => {
        this._setVisible(false);
        const span = this.placeholder && this.placeholder.querySelector("span");
        if (span) span.textContent = "画面流暂不可用，3 秒后自动重试…";
        if (!this.frozen && Date.now() - this.startedAt > 3000) {
          setTimeout(() => this.startStream(), 3000);
        }
      });
    }
  }

  window.VisionViewController = VisionViewController;
})();
