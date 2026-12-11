local total = 0
for it = 0, 29999 do
    local tmp = {}
    for j = 0, 63 do
        tmp[j + 1] = it + j
    end
    local tag = "iter=" .. tostring(it) .. ":last=" .. tostring(tmp[64])
    total = total + tmp[1] + tmp[64] + #tag
end
print(total)
