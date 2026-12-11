let total = 0;
for (let i = 0; i < 50000; i++) {
    const line = "  12,34,56,78,90  ";
    const clean = line.trim();
    const parts = clean.split(",");
    for (let j = 0; j < parts.length; j++) {
        total += parseInt(parts[j], 10);
    }
}
console.log(total);
