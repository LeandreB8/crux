local total = 0
for i = 1, 50000 do
    local line = "  12,34,56,78,90  "
    local clean = line:match("^%s*(.-)%s*$")
    for part in clean:gmatch("[^,]+") do
        total = total + tonumber(part)
    end
end
print(total)
