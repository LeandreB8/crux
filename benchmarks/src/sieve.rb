N = 1_000_000
is_prime = Array.new(N + 1, true)
is_prime[0] = false
is_prime[1] = false
p = 2
while p * p <= N
  if is_prime[p]
    m = p * p
    while m <= N
      is_prime[m] = false
      m += p
    end
  end
  p += 1
end
count = 0
i = 2
while i <= N
  count += 1 if is_prime[i]
  i += 1
end
puts count
