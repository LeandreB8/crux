const N = 1000000;
const isPrime = new Uint8Array(N + 1).fill(1);
isPrime[0] = 0;
isPrime[1] = 0;
for (let p = 2; p * p <= N; p++) {
    if (isPrime[p] === 1) {
        for (let m = p * p; m <= N; m += p) {
            isPrime[m] = 0;
        }
    }
}
let count = 0;
for (let i = 2; i <= N; i++) {
    if (isPrime[i] === 1) count++;
}
console.log(count);
