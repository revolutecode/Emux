[Helper]

import Owner

global Reveal() i32 {
    return Owner::SecretFn() + Owner::Public()
}
