#ifndef FINAL_H
#define FINAL_H

#include "rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* U/V roughness for subsequent opaque metal draws. Two negative values disable it. */
RtVoid finalAnisotropy(RtFloat roughnessU, RtFloat roughnessV);

#ifdef __cplusplus
}
#endif

#endif /* FINAL_H */
