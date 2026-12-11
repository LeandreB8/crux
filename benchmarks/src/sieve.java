import java.util.Arrays;

public class sieve {
    public static void main(String[] args) {
        final int N = 1000000;
        byte[] isPrime = new byte[N + 1];
        Arrays.fill(isPrime, (byte) 1);
        isPrime[0] = 0;
        isPrime[1] = 0;
        for (int p = 2; p * p <= N; p++) {
            if (isPrime[p] == 1) {
                for (int m = p * p; m <= N; m += p) {
                    isPrime[m] = 0;
                }
            }
        }
        long count = 0;
        for (int i = 2; i <= N; i++) {
            if (isPrime[i] == 1) count++;
        }
        System.out.println(count);
    }
}
