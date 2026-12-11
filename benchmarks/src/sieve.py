N = 1000000
is_prime = bytearray([1]) * (N + 1)
is_prime[0] = 0
is_prime[1] = 0
p = 2
while p * p <= N:
    if is_prime[p]:
        m = p * p
        while m <= N:
            is_prime[m] = 0
            m += p
    p += 1
count = 0
for i in range(2, N + 1):
    if is_prime[i]:
        count += 1
print(count)
