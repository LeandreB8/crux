local COUNT = 5000
local ps = {}
for i = 0, COUNT - 1 do
    ps[i + 1] = { x = i * 0.1, y = i * 0.2 + 10.0, vx = 1.5, vy = 0.5 }
end
local dt = 0.016
for t = 1, 100 do
    for i = 1, COUNT do
        local p = ps[i]
        p.vy = p.vy - 9.81 * dt
        p.x = p.x + p.vx * dt
        p.y = p.y + p.vy * dt
        if p.y < 0.0 then
            p.y = -p.y
            p.vy = -p.vy * 0.9
        end
    end
end
local sum = 0.0
for i = 1, COUNT do
    sum = sum + ps[i].x + ps[i].y
end
print(math.floor(sum))
