package main

import "fmt"

func main() {
	const N int64 = 150000
	m := make(map[int64]int64)
	var k int64 = 1
	for i := int64(0); i < N; i++ {
		k = (k*1103515245 + 12345) % 2147483647
		m[k%100000] = i
	}
	var sum int64
	k = 1
	for i := int64(0); i < N; i++ {
		k = (k*1103515245 + 12345) % 2147483647
		sum += m[k%100000]
	}
	fmt.Println(sum)
}
