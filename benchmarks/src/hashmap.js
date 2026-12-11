const N = 150000;
const map = new Map();
let k = 1n;
for (let i = 0; i < N; i++) {
    k = (k * 1103515245n + 12345n) % 2147483647n;
    map.set(Number(k % 100000n), i);
}
let sum = 0;
k = 1n;
for (let i = 0; i < N; i++) {
    k = (k * 1103515245n + 12345n) % 2147483647n;
    const v = map.get(Number(k % 100000n));
    if (v !== undefined) sum += v;
}
console.log(sum);
