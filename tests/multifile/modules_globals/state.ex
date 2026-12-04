[State]

global counter : i32 = 5

global Bump() i32 {
    counter = counter + 1
    return counter
}
