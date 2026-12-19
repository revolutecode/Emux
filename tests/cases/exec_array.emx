// case: array_typed
// Arrays como tipo de elemento de bloco: u32[8], i16[4], i16[4][4], array em struct.

[Main]

[[packed]]
struct Row {
    vals : i16[4]
}

global arr : u32[8]
global mat : i16[4][4]
global rows : Row[2]

global Start() i32 {
    local total : i32 = 0

    // u32[8]
    arr[0] = 10
    arr[1] = 20
    arr[2] = 30
    total = total + arr[0] + arr[1] + arr[2]   // 60

    // i16[4] local
    local vec : i16[4]
    vec[0] = 5
    vec[1] = 7
    total = total + vec[0] + vec[1]             // +12 = 72

    // i16[4][4] (array de arrays)
    mat[0][0] = 3
    mat[1][2] = 4
    mat[3][3] = 5
    total = total + mat[0][0] + mat[1][2] + mat[3][3]  // +12 = 84

    // Struct com campo array
    rows[0].vals[0] = 1
    rows[0].vals[1] = 2
    total = total + rows[0].vals[0] + rows[0].vals[1]  // +3 = 87

    return total
}
