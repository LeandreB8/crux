total = 0
for it in range(30000):
    tmp = []
    for j in range(64):
        tmp.append(it + j)
    tag = f"iter={it}:last={tmp[63]}"
    total += tmp[0] + tmp[63] + len(tag)
print(total)
