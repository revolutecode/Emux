[Main]
cimport Api from "api.h"
cimport Direct from "direct.c"
global Start() i32 {
    return Api::compute(7, 4) + Direct::twice(1)
}
