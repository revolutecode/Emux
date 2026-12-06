[Types]

using Counter = u32

global Bump(value : Counter) Counter {
    return value + 2
}
