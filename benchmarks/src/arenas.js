let total = 0;
for (let it = 0; it < 30000; it++) {
    const tmp = [];
    for (let j = 0; j < 64; j++) tmp.push(it + j);
    const tag = `iter=${it}:last=${tmp[63]}`;
    total += tmp[0] + tmp[63] + tag.length;
}
console.log(total);
