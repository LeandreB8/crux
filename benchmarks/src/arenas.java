import java.util.ArrayList;

public class arenas {
    public static void main(String[] args) {
        long total = 0;
        for (int it = 0; it < 30000; it++) {
            ArrayList<Integer> tmp = new ArrayList<>();
            for (int j = 0; j < 64; j++) {
                tmp.add(it + j);
            }
            String tag = "iter=" + it + ":last=" + tmp.get(63);
            total += tmp.get(0) + tmp.get(63) + tag.length();
        }
        System.out.println(total);
    }
}
