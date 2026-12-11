local N = 150000
local map = {}
local k = 1
for i = 0, N - 1 do
    k = (k * 1103515245 + 12345) % 2147483647
    map[k % 100000] = i
end
local sum = 0
k = 1
for i = 0, N - 1 do
    k = (k * 1103515245 + 12345) % 2147483647
    local v = map[k % 100000]
    if v ~= nil then sum = sum + v end
end
print(sum)
