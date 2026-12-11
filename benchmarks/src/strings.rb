total = 0
50_000.times do
  line = "  12,34,56,78,90  "
  clean = line.strip
  clean.split(",").each { |p| total += p.to_i }
end
puts total
