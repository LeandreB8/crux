public class particles {
    static final class Particle {
        double x, y, vx, vy;
        Particle(double x, double y, double vx, double vy) {
            this.x = x; this.y = y; this.vx = vx; this.vy = vy;
        }
        void step(double dt) {
            vy -= 9.81 * dt;
            x += vx * dt;
            y += vy * dt;
            if (y < 0.0) {
                y = -y;
                vy = -vy * 0.9;
            }
        }
    }

    public static void main(String[] args) {
        final int COUNT = 5000;
        Particle[] ps = new Particle[COUNT];
        for (int i = 0; i < COUNT; i++) {
            double fi = (double) i;
            ps[i] = new Particle(fi * 0.1, fi * 0.2 + 10.0, 1.5, 0.5);
        }
        for (int t = 0; t < 100; t++) {
            for (int i = 0; i < COUNT; i++) {
                ps[i].step(0.016);
            }
        }
        double sum = 0.0;
        for (int i = 0; i < COUNT; i++) {
            sum += ps[i].x + ps[i].y;
        }
        System.out.println((long) sum);
    }
}
