// Manifest generation (design §6.1-§6.3): merge the three declaration
// layers (source > capability table > auto components), validate
// @附加清单 fragments (§6.2), emit AXML (§6.3), then re-parse the
// emitted bytes as a self-check (MFT-312 on mismatch).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "common/diagnostics.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

// Driver seam (design §1.2.10): declaration table -> AXML bytes.
// `${参数名}` substitution uses an empty parameter map (unknown
// parameters are MFT-305); use the overload below to supply constants.
std::vector<uint8_t> generate_manifest_axml(const ManifestDecl& decl,
                                            const BindingTable& bindings,
                                            Diagnostics& diags);

// With constant parameters for `${...}` substitution in @附加清单
// fragments (design §6.2: only string constants).
std::vector<uint8_t> generate_manifest_axml(
    const ManifestDecl& decl, const BindingTable& bindings,
    const std::map<std::string, std::string>& constant_params,
    Diagnostics& diags);

// Parse one @附加清单 fragment (single XML root element) into a
// structured ManifestNode. False + MFT-303 on malformed XML.
bool parse_manifest_fragment(const std::string& content,
                             const std::string& mount,
                             ManifestNode* out, Diagnostics& diags,
                             const std::string& file_path = "");

// Android permission / package name shape (§6.1/§6.3).
bool is_valid_permission_name(const std::string& name);
bool is_valid_package_name(const std::string& name);

}  // namespace tiedirect
