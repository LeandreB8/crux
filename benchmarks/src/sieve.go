package main

import "fmt"

func main() {
	const N = 1000000
	isPrime := make([]uint8, N+1)
	for i := 2; i <= N; i++ {
		isPrime[i] = 1
	}
	for p := 2; p*p <= N; p++ {
		if isPrime[p] == 1 {
			for m := p * p; m <= N; m += p {
				isPrime[m] = 0
			}
		}
	}
	var count int64
	for i := 2; i <= N; i++ {
		if isPrime[i] == 1 {
			count++
		}
	}
	fmt.Println(count)
}
