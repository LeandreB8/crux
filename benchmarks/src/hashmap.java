import java.util.HashMap;

public class hashmap {
    public static void main(String[] args) {
        final long N = 150000;
        HashMap<Long, Long> map = new HashMap<>();
        long k = 1;
        for (long i = 0; i < N; i++) {
            k = (k * 1103515245L + 12345L) % 2147483647L;
            map.put(k % 100000L, i);
        }
        long sum = 0;
        k = 1;
        for (long i = 0; i < N; i++) {
            k = (k * 1103515245L + 12345L) % 2147483647L;
            Long v = map.get(k % 100000L);
            if (v != null) sum += v;
        }
        System.out.println(sum);
    }
}
