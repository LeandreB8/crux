total = 0
for _ in range(50000):
    line = "  12,34,56,78,90  "
    clean = line.strip()
    parts = clean.split(",")
    for p in parts:
        total += int(p)
print(total)
