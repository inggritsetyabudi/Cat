/* Test-only free oracle for the two minimal String cleanup fixtures.
 *
 * The composition runner renames @free calls in a copy of
 * runtime-ir.ll to @claw.observe.free and relinks the program .ll
 * against that copy plus this file. Every observed cleanup still
 * calls the real free; nothing is suppressed. The dotted symbol name
 * needs an asm label: it is not a valid C identifier.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

void claw_observe_free(void* pointer) __asm__("claw.observe.free");

void claw_observe_free(void* pointer) {
    if (pointer != NULL) {
        puts("cleanup");
    }
    free(pointer);
}
