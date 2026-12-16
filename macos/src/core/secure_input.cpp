#include "secure_input.h"

#include <Carbon/Carbon.h>

bool TipIsSecureEventInputEnabled()
{
    return IsSecureEventInputEnabled();
}
