// Android's list of what a device is. A PC has none: everything is unset, as Android answers for a name it does not know.
#pragma once
#define PROP_VALUE_MAX 92
static inline int __system_property_get(const char*, char* value) { value[0] = 0; return 0; }
