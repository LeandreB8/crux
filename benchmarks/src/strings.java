public class strings {
    public static void main(String[] args) {
        long total = 0;
        for (int i = 0; i < 50000; i++) {
            String line = "  12,34,56,78,90  ";
            String clean = line.trim();
            String[] parts = clean.split(",");
            for (String p : parts) {
                total += Integer.parseInt(p);
            }
        }
        System.out.println(total);
    }
}
