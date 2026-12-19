// case: struct_method - metodo Go-style com receiver por valor
// Testa declaracao de struct com metodo, chamada de metodo e acesso a campos.
[Main]

global struct Point {
    x : i32
    y : i32

    func (s: Point) add(i : i32) i32 {
        return s.x + s.y + i
    }

    func (s: Point) scale(f : i32) Point {
        local r : Point
        r.x = s.x * f
        r.y = s.y * f
        return r
    }
}

global Start() i32 {
    local p : Point
    p.x = 10
    p.y = 20
    return p.add(5)
}
