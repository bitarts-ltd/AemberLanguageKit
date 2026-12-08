/**
    @file aember_loader.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    For loaders that only read packs' data.
    @details
    A loader that reads a pack's descriptor and calls its grammars, but
    none of its functions (an editor parsing as the user types), still
    passes the entry point a host. aember_data_only_host() is one whose
    functions all fail with AEMBER_UNSUPPORTED, reply nothing, and log
    nothing, as aember_pack.h allows. Packs don't include this header.
*/

#ifndef AEMBER_LOADER_H
#define AEMBER_LOADER_H

#include "aember_pack.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief A host whose functions all fail, for reading packs' data.
/// @details
/// The table is static and the same for every call; its app version and
/// platform are those of the first call.
/// @param app_version The loader's version ("1.0.10")
/// @param platform The platform ("macos")
/// @return The host, valid for the rest of the process
const aember_host_t *aember_data_only_host(const char *app_version, const char *platform);

/// @brief Calls a pack's entry point.
/// @param entry The address of the pack's aember_pack_entry
/// @param host The host to pass it
/// @return The pack's descriptor
const aember_pack_t *aember_call_entry(const void *entry, const aember_host_t *host);

/// @brief Calls a language's grammar function.
/// @param language The language, whose grammar isn't NULL
/// @return The grammar's TSLanguage
const void *aember_call_grammar(const aember_language_t *language);

#ifdef __cplusplus
}
#endif

#endif
