N = 150_000
map = {}
k = 1
N.times do |i|
  k = (k * 1103515245 + 12345) % 2147483647
  map[k % 100000] = i
end
sum = 0
k = 1
N.times do
  k = (k * 1103515245 + 12345) % 2147483647
  v = map[k % 100000]
  sum += v if v
end
puts sum
