package main

import "fmt"

func main() {
	var total int64
	for it := int32(0); it < 30000; it++ {
		var tmp []int32
		for j := int32(0); j < 64; j++ {
			tmp = append(tmp, it+j)
		}
		tag := fmt.Sprintf("iter=%d:last=%d", it, tmp[63])
		total += int64(tmp[0]) + int64(tmp[63]) + int64(len(tag))
	}
	fmt.Println(total)
}
