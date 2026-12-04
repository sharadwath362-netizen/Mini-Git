// Visual effects: particles, cursor aura & trail, progress bar, telemetry clock, card tilt
export function initEffects() {
  const $ = (s) => document.querySelector(s);
  const $$ = (s, r = document) => [...r.querySelectorAll(s)];
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  if (reduced) document.body.classList.add('reduced');

  // Scroll progress bar
  const progress = $('#progressBar');
  function updateProgress() {
    const max = document.documentElement.scrollHeight - innerHeight;
    if (progress) progress.style.width = (max > 0 ? (scrollY / max) * 100 : 0) + '%';
  }
  addEventListener('scroll', updateProgress, { passive: true });
  updateProgress();

  // Reveal on scroll
  function reveal() {
    $$('.reveal-up').forEach((el) => {
      if (el.getBoundingClientRect().top < innerHeight * 0.88) el.classList.add('visible');
    });
  }
  addEventListener('scroll', reveal, { passive: true });
  reveal();

  // Magnetic buttons & subtle card tilt
  $$('.magnetic').forEach((el) => {
    el.addEventListener('pointermove', (e) => {
      if (reduced) return;
      const r = el.getBoundingClientRect();
      const x = (e.clientX - (r.left + r.width / 2)) * 0.18;
      const y = (e.clientY - (r.top + r.height / 2)) * 0.18;
      el.style.transform = `translate3d(${x}px,${y}px,0)`;
    });
    el.addEventListener('pointerleave', () => { el.style.transform = 'translate3d(0,0,0)'; });
  });

  $$('.tilt').forEach((el) => {
    el.addEventListener('pointermove', (e) => {
      if (reduced) return;
      const r = el.getBoundingClientRect();
      const x = e.clientX - r.left;
      const y = e.clientY - r.top;
      const rx = ((y / r.height) - 0.5) * -2.2;
      const ry = ((x / r.width) - 0.5) * 2.5;
      el.style.setProperty('--cx', x + 'px');
      el.style.setProperty('--cy', y + 'px');
      el.style.transform = `perspective(1200px) rotateX(${rx}deg) rotateY(${ry}deg)`;
    }, { passive: true });
    el.addEventListener('pointerleave', () => { el.style.transform = 'none'; });
  });

  // GSAP hero reveal
  if (window.gsap) {
    try {
      if (window.ScrollTrigger) gsap.registerPlugin(ScrollTrigger);
      gsap.to('.reveal span', { y: '0%', duration: 1.05, stagger: 0.12, ease: 'power4.out', delay: 0.15 });
      gsap.fromTo('.hero-copy,.actions,.hash-strip', { y: 24, autoAlpha: 0 }, { y: 0, autoAlpha: 1, duration: 0.8, stagger: 0.1, delay: 0.45, ease: 'power3.out' });
      if (window.ScrollTrigger) {
        gsap.utils.toArray('.feature,.bento-card,.studio,.arena,.cli').forEach((el) =>
          gsap.fromTo(el, { y: 45, autoAlpha: 0 }, { y: 0, autoAlpha: 1, duration: 0.85, ease: 'power3.out', scrollTrigger: { trigger: el, start: 'top 85%', once: true } })
        );
        ScrollTrigger.refresh();
      }
    } catch (_) {}
  }

  // Background particle canvas
  const canvas = $('#particles');
  if (canvas) {
    const ctx = canvas.getContext('2d');
    let pts = [];
    function resize() {
      const dpr = Math.min(devicePixelRatio || 1, 1.5);
      canvas.width = innerWidth * dpr;
      canvas.height = innerHeight * dpr;
      canvas.style.width = innerWidth + 'px';
      canvas.style.height = innerHeight + 'px';
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      pts = Array.from({ length: Math.min(55, Math.floor(innerWidth / 22)) }, () => ({
        x: Math.random() * innerWidth,
        y: Math.random() * innerHeight,
        vx: (Math.random() - 0.5) * 0.12,
        vy: (Math.random() - 0.5) * 0.12,
        r: Math.random() * 1.4 + 0.25,
        a: Math.random() * 0.45 + 0.1,
      }));
    }
    function loop() {
      ctx.clearRect(0, 0, innerWidth, innerHeight);
      for (let i = 0; i < pts.length; i++) {
        const p = pts[i];
        p.x += p.vx; p.y += p.vy;
        if (p.x < 0) p.x = innerWidth; else if (p.x > innerWidth) p.x = 0;
        if (p.y < 0) p.y = innerHeight; else if (p.y > innerHeight) p.y = 0;
        ctx.beginPath();
        ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2);
        ctx.fillStyle = `rgba(130,255,210,${p.a})`;
        ctx.fill();
        for (let j = i + 1; j < pts.length; j++) {
          const q = pts[j], dx = p.x - q.x, dy = p.y - q.y, d = dx * dx + dy * dy;
          if (d < 13000) {
            ctx.beginPath();
            ctx.moveTo(p.x, p.y);
            ctx.lineTo(q.x, q.y);
            ctx.strokeStyle = `rgba(73,243,166,${(1 - d / 13000) * 0.05})`;
            ctx.stroke();
          }
        }
      }
      requestAnimationFrame(loop);
    }
    addEventListener('resize', resize);
    resize();
    if (!reduced) loop();
  }

  // Telemetry clock
  const telemetryClock = $('#telemetryClock');
  const clockStart = performance.now();
  setInterval(() => {
    if (!telemetryClock) return;
    const t = Math.floor((performance.now() - clockStart) / 1000);
    telemetryClock.textContent = [Math.floor(t / 3600), Math.floor((t % 3600) / 60), t % 60]
      .map((v) => String(v).padStart(2, '0'))
      .join(':');
  }, 1000);

  // Cursor aura + 6-dot trail
  if (!reduced) {
    const aura = $('.cursor-aura');
    const signal = $('#signalText'), velocity = $('#velocityText');
    let lx = innerWidth * 0.5, ly = innerHeight * 0.5, px = lx, py = ly, last = performance.now();
    const dots = [];
    for (let i = 0; i < 6; i++) {
      const d = document.createElement('i');
      d.className = 'trail-dot';
      d.style.opacity = (1 - i / 7) * 0.32;
      d.style.width = d.style.height = (4.5 - i * 0.35) + 'px';
      document.body.appendChild(d);
      dots.push({ el: d, x: lx, y: ly });
    }
    addEventListener('pointermove', (e) => {
      lx = e.clientX; ly = e.clientY;
      const now = performance.now(), dt = Math.max(16, now - last);
      const speed = Math.hypot(lx - px, ly - py) / dt;
      px = lx; py = ly; last = now;
      if (velocity) velocity.textContent = speed.toFixed(2) + ' px/ms';
      if (signal) signal.textContent = speed > 0.9 ? 'GRAPH / TURBULENT' : speed > 0.25 ? 'GRAPH / ACTIVE' : 'GRAPH / STABLE';
    }, { passive: true });
    function tick() {
      if (aura) aura.style.transform = `translate3d(${lx - 160}px,${ly - 160}px,0)`;
      let x = lx, y = ly;
      dots.forEach((d, i) => {
        d.x += (x - d.x) * (0.32 - i * 0.02);
        d.y += (y - d.y) * (0.32 - i * 0.02);
        d.el.style.transform = `translate3d(${d.x}px,${d.y}px,0)`;
        x = d.x; y = d.y;
      });
      requestAnimationFrame(tick);
    }
    tick();
  }
}
