public class fib {
    static long calc(long n) {
        if (n <= 1) return n;
        return calc(n - 1) + calc(n - 2);
    }

    public static void main(String[] args) {
        System.out.println(calc(38));
    }
}
