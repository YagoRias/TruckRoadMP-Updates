// TruckRoadMP Seasonal Visual Effects (Snow & Ambient Particles)
(function() {
    let canvas = null;
    let ctx = null;
    let animId = null;
    let particles = [];
    let enabled = true;

    function initSeasonal() {
        if (!canvas) {
            canvas = document.createElement('canvas');
            canvas.id = 'seasonEffectsCanvas';
            canvas.style.position = 'fixed';
            canvas.style.top = '0';
            canvas.style.left = '0';
            canvas.style.width = '100vw';
            canvas.style.height = '100vh';
            canvas.style.pointerEvents = 'none';
            canvas.style.zIndex = '0'; // Behind cockpits and modals
            canvas.style.opacity = '0.7';
            document.body.prepend(canvas);
        }

        ctx = canvas.getContext('2d');
        resize();
        window.removeEventListener('resize', resize);
        window.addEventListener('resize', resize);

        // Populate gentle snowflake particles
        particles = [];
        const count = 40;
        for (let i = 0; i < count; i++) {
            particles.push({
                x: Math.random() * (canvas.width || window.innerWidth),
                y: Math.random() * (canvas.height || window.innerHeight),
                radius: Math.random() * 2.2 + 0.8,
                speedY: Math.random() * 0.9 + 0.4,
                speedX: (Math.random() - 0.5) * 0.4,
                opacity: Math.random() * 0.6 + 0.25,
                swing: Math.random() * 2 * Math.PI,
                swingSpeed: Math.random() * 0.02 + 0.01
            });
        }

        if (enabled) {
            start();
        } else {
            stop();
        }
    }

    function resize() {
        if (!canvas) return;
        canvas.width = window.innerWidth;
        canvas.height = window.innerHeight;
    }

    function render() {
        if (!enabled || !ctx || !canvas) return;
        ctx.clearRect(0, 0, canvas.width, canvas.height);

        for (let i = 0; i < particles.length; i++) {
            const p = particles[i];
            p.swing += p.swingSpeed;
            p.y += p.speedY;
            p.x += p.speedX + Math.sin(p.swing) * 0.35;

            if (p.y > canvas.height) {
                p.y = -6;
                p.x = Math.random() * canvas.width;
            }
            if (p.x > canvas.width) p.x = 0;
            if (p.x < 0) p.x = canvas.width;

            ctx.beginPath();
            ctx.arc(p.x, p.y, p.radius, 0, Math.PI * 2);
            ctx.fillStyle = `rgba(255, 255, 255, ${p.opacity})`;
            ctx.fill();
        }

        animId = requestAnimationFrame(render);
    }

    function start() {
        if (animId) cancelAnimationFrame(animId);
        if (canvas) canvas.style.display = 'block';
        render();
    }

    function stop() {
        if (animId) cancelAnimationFrame(animId);
        animId = null;
        if (ctx && canvas) {
            ctx.clearRect(0, 0, canvas.width, canvas.height);
            canvas.style.display = 'none';
        }
    }

    window.setSeasonEffects = function(active) {
        enabled = Boolean(active);
        localStorage.setItem('tr_season_effects', enabled ? 'true' : 'false');
        if (enabled) {
            if (!canvas) initSeasonal();
            else start();
        } else {
            stop();
        }
    };

    window.isSeasonEffectsEnabled = function() {
        return enabled;
    };

    document.addEventListener('DOMContentLoaded', () => {
        const saved = localStorage.getItem('tr_season_effects');
        // Default to enabled (true)
        enabled = saved !== 'false';
        initSeasonal();
    });
})();
