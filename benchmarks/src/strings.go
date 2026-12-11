package main

import (
	"fmt"
	"strconv"
	"strings"
)

func main() {
	var total int64
	for i := 0; i < 50000; i++ {
		line := "  12,34,56,78,90  "
		clean := strings.TrimSpace(line)
		parts := strings.Split(clean, ",")
		for _, p := range parts {
			v, _ := strconv.Atoi(p)
			total += int64(v)
		}
	}
	fmt.Println(total)
}
