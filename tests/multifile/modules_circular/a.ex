[A]

import B

global AValue() i32 {
    return 1
}

global CallB() i32 {
    return B::BValue()
}
