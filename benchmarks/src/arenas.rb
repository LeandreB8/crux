total = 0
30_000.times do |it|
  tmp = []
  64.times { |j| tmp << (it + j) }
  tag = "iter=#{it}:last=#{tmp[63]}"
  total += tmp[0] + tmp[63] + tag.length
end
puts total
