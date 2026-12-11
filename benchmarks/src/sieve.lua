local N = 1000000
local is_prime = {}
for i = 0, N do is_prime[i] = true end
is_prime[0] = false
is_prime[1] = false
local p = 2
while p * p <= N do
    if is_prime[p] then
        local m = p * p
        while m <= N do
            is_prime[m] = false
            m = m + p
        end
    end
    p = p + 1
end
local count = 0
for i = 2, N do
    if is_prime[i] then count = count + 1 end
end
print(count)
