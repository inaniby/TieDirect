// synth_classes.h -- synthetic inner classes + lifecycle overrides
// (stage-3 W3): attach the IR lowering products to the carrier skeleton
// and fill their template method bodies.
//
//   * Synthetic inner class (anon class / lambda): one CarrierClass per
//     IrSyntheticClass, binary name = dotted name with '.' -> '/'
//     (e.g. "示例/主窗口$1"); super = base binary (interface base ->
//     "java/lang/Object"); interfaces = [base] for an interface base;
//     captured fields as ACC_PRIVATE|ACC_FINAL fields; <init> template
//     (invoke-direct super <init>()V + iput* per captured field) and a
//     stub body for the functional method (valid return per return
//     type; W4 fills real codegen).
//   * Lifecycle override: appended to the TieDirectActivity carrier as
//     a same-named method (descriptor + access flags from the shared
//     lifecycle table), stub body (return-void; W4 fills the real body),
//     NOT a synthetic method.
//
// The <init> bodies need method/field indices, which only exist after
// build_ref_tables: attach_synthetic_classes appends the classes with
// placeholder (empty) <init> bodies, and fill_synthetic_methods fills
// them once the tables are built. Functional-method and lifecycle
// stubs carry no references, so attach builds them complete.
//
// Name conflict (TD-D-121, finalized W3; free-checked repo-wide):
// a synthetic class binary name colliding with a binding-table class
// or with a class already in the skeleton is an error, never a silent
// rename (design §3.6, same rule as §3.4).
#pragma once

#include <string>

#include "backend-dex/carrier_templates.h"
#include "binding/binding_table.h"
#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
#include "common/diagnostics.h"
#include "ir/ir.h"

namespace tiedirect {

// Dotted qualified name -> DEX binary name ('.' -> '/', '$' kept).
std::string synthetic_binary_name(const std::string& qualified_name);

// Append synthetic CarrierClasses (placeholder <init> bodies) and
// lifecycle override methods (complete stubs) to the skeleton.
// Returns false when diags has errors (TD-D-121 name conflict).
// D-INT-80：carrier_kind 决定 onCreate/onStart/onDestroy 是否改名
// （Activity 模式下改名 "<名>$td"，供 build_carriers 的包装体调用）。
bool attach_synthetic_classes(const IrModule& ir, CarrierSet& skeleton,
                              const BindingTable* bindings,
                              Diagnostics& diags,
                              CarrierKind carrier_kind = CarrierKind::kNative);

// Fill the synthetic <init> bodies with real indices (invoke-direct
// super <init> + iput* per captured field). Call after
// build_ref_tables, before the carrier fill loop (the loop skips
// synthetic classes). D-INT-63: refs are written as fixups (placeholder
// 0) and resolved by patch_carrier_refs, not by direct table indices.
// Returns false when diags has errors.
bool fill_synthetic_methods(CarrierSet& skeleton, const IrModule& ir,
                            Diagnostics& diags);

}  // namespace tiedirect
