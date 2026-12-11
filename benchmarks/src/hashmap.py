N = 150000
m = {}
k = 1
for i in range(N):
    k = (k * 1103515245 + 12345) % 2147483647
    m[k % 100000] = i
total = 0
k = 1
for _ in range(N):
    k = (k * 1103515245 + 12345) % 2147483647
    total += m.get(k % 100000, 0)
print(total)
