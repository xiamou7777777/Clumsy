#ifndef CLUMSY_PROCESS_PICKER_H
#define CLUMSY_PROCESS_PICKER_H

#include "process_inventory.h"

/* Opens an owned modal dialog. Cancel or an error leaves selected unchanged.
 * The caller must reopen and validate the returned identity before using it. */
BOOL processPickerChoose(HWND owner, const ProcessEntry *current, ProcessEntry *selected);

#endif
