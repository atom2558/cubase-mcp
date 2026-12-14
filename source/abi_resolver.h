// Finds Cubase internals by their code at run time (docs/robustness.md, section 4).
// Nothing here depends on the Cubase version number: a method is used where its code is found,
// a vtable that shifted (a base class gained a virtual method) is followed, and what cannot be
// found unambiguously is reported as missing instead of guessed.
#pragma once

#include "nlohmann/json.hpp"
#include <cstdint>
#include <string>

namespace Abi {

/** A virtual method of an internal Cubase class: id in the fingerprint table, slot in the analysed build. */
struct Method
{
	const char* id;
	int slot;
};

/** Slot of method m in obj's primary vtable. Throws std::runtime_error when it cannot be confirmed. */
int slotOf (const void* obj, const Method& m);

/** Address of a non-virtual Cubase function (CodePattern id). Throws when not found exactly once. */
void* function (const char* id);

/** Address loaded by the adrp/add pair of a data-reference pattern. Throws when not found exactly once. */
void* dataRef (const char* id);

/** How every dependency resolved so far was found (for cubase_status). */
nlohmann::json report ();

/** Tests: treat [base, base + size) as the code to search and accept these pointers as code. */
void setCodeRangeForTests (const void* base, size_t size);

} // namespace Abi
