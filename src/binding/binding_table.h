// Binding table (design §5.4): one record per class, keyed by binary
// name, plus (name, descriptor) method lookup and the Chinese-name
// reverse indexes filled in by dt_validator after validation (§5.6).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "binding/class_file.h"
#include "binding/descriptor.h"
#include "binding/r_table.h"
#include "binding/resource_pool.h"
#include "common/diagnostics.h"

namespace tiedirect {

// One source that contributed byte-identical class bytes.
struct SourceRef {
  std::string package_path;  // dependency path, e.g. "libs/appcompat.aar"
  std::string entry_path;    // "androidx/....class"; aar: "classes.jar!androidx/....class"
  std::string sha256;        // hex, of the raw class bytes
  uint16_t major = 0;
  uint16_t minor = 0;
  uint16_t mr_version = 0;  // multi-release JAR version taken; 0 = root entry
  bool packaged = true;     // false when the dependency is 不打包 (compile-only)
};

struct FieldInfo {
  std::string name;
  JvmTypeRef type;
  std::string descriptor;
  uint16_t access_flags = 0;
  bool is_static = false;
  bool is_final = false;
  bool is_volatile = false;
  bool is_transient = false;
  bool has_constant_value = false;
  ConstantValue constant_value;
  std::string generic_signature;
};

struct MethodInfo {
  std::string name;
  std::string descriptor;
  std::vector<JvmTypeRef> param_types;
  JvmTypeRef return_type;
  // Descriptor-level views (sema/overload diagnostics use these).
  std::string return_type_descriptor() const {
    return return_type.ToDescriptor();
  }
  std::vector<std::string> param_type_descriptors() const {
    std::vector<std::string> out;
    for (const auto& t : param_types) out.push_back(t.ToDescriptor());
    return out;
  }
  uint16_t access_flags = 0;
  bool is_static = false;
  bool is_abstract = false;
  bool is_native = false;
  bool is_varargs = false;
  bool is_constructor = false;  // name == "<init>"
  bool is_static_init = false;  // name == "<clinit>"
  std::string generic_signature;
  std::vector<std::string> exceptions;
};

struct ClassRecord {
  std::string binary_name;  // e.g. "android/app/Activity"
  std::string simple_name;  // from InnerClasses; top-level = last segment
  std::string package_name;  // e.g. "android/app"; empty for default package
  std::string super_name;   // empty for java/lang/Object itself
  std::vector<std::string> interfaces;
  uint16_t access_flags = 0;
  bool is_interface = false;
  bool is_enum = false;
  bool is_annotation = false;
  bool is_abstract = false;
  bool is_final = false;
  std::vector<FieldInfo> fields;
  std::vector<MethodInfo> methods;
  std::vector<SourceRef> sources;  // all byte-identical sources (D-N2)
  std::string source_file;
  // The R.txt entries contributed by the AAR(s) this class came from are
  // kept in RTable (r_table.h), not here.
};

struct BindingOptions {
  uint16_t max_class_major = 52;  // > this: BND-121 (design §5.3 filter table)
  bool keep_private = false;  // false: private members dropped unless a .d.t
                              // names them (dt_validator re-adds them)
  bool keep_synthetic = false;  // false: drop ACC_SYNTHETIC / ACC_BRIDGE
};

class BindingTable {
 public:
  // Load jar/aar archives (flat list, each named explicitly; no transitive
  // resolution in stage 1). Any failure records BND-1xx diagnostics and
  // the returned table must be treated as unusable (has_errors() is set).
  // Duplicate classes: byte-identical (SHA-256) sources are merged into
  // one record; different bytes are BND-131 (all conflicts reported).
  // Naming: snake_case is primary (design §1.2.9 + driver seam); the
  // CamelCase spellings are forwarding aliases.
  static BindingTable load(const std::vector<std::string>& archives,
                           Diagnostics& diags);
  static BindingTable load(const std::vector<std::string>& archives,
                           const BindingOptions& opts, Diagnostics& diags);
  static BindingTable Load(const std::vector<std::string>& archives,
                           Diagnostics& diags) {
    return load(archives, diags);
  }
  static BindingTable Load(const std::vector<std::string>& archives,
                           const BindingOptions& opts, Diagnostics& diags) {
    return load(archives, opts, diags);
  }

  // Load from parsed @外部依赖库 declarations (dependency.h). Expands
  // directories, applies 不打包 / 排除, then delegates to load().
  static BindingTable load_from_dependencies(
      const std::vector<std::string>& archive_paths,
      const std::vector<bool>& packaged_flags,
      const std::vector<std::vector<std::string>>& exclusions,
      const BindingOptions& opts, Diagnostics& diags);
  static BindingTable LoadFromDependencies(
      const std::vector<std::string>& archive_paths,
      const std::vector<bool>& packaged_flags,
      const std::vector<std::vector<std::string>>& exclusions,
      const BindingOptions& opts, Diagnostics& diags) {
    return load_from_dependencies(archive_paths, packaged_flags, exclusions,
                                  opts, diags);
  }

  // Lookup by JVM binary name, falling back to the Chinese-name reverse
  // index (filled by dt_validator). Matches the sema stub's "qualified
  // name OR binary name" behaviour.
  const ClassRecord* find_class(const std::string& name) const;
  const ClassRecord* FindClass(const std::string& name) const {
    return find_class(name);
  }
  // Exact (name, descriptor) hit; descriptor may be "" to match the
  // first overload with this name.
  const MethodInfo* find_method(const std::string& class_name,
                                const std::string& name,
                                const std::string& descriptor = "") const;
  const MethodInfo* find_method(const ClassRecord& cls,
                                const std::string& name,
                                const std::string& descriptor = "") const;
  const MethodInfo* FindMethod(const std::string& class_name,
                               const std::string& name,
                               const std::string& descriptor) const {
    return find_method(class_name, name, descriptor);
  }
  // All overload candidates with this name (sema resolves overloads).
  std::vector<const MethodInfo*> find_methods_by_name(
      const std::string& class_name, const std::string& name) const;
  std::vector<const MethodInfo*> FindMethodsByName(
      const std::string& class_name, const std::string& name) const {
    return find_methods_by_name(class_name, name);
  }
  const FieldInfo* find_field(const std::string& class_name,
                              const std::string& name) const;
  const FieldInfo* find_field(const ClassRecord& cls,
                              const std::string& name) const;
  const FieldInfo* FindField(const std::string& class_name,
                             const std::string& name) const {
    return find_field(class_name, name);
  }
  // Is `binary_name` the same class as `ancestor_binary_name`, or a
  // subclass of it (super-chain walk)? A chain that breaks early (a
  // parent missing from the table) returns false: subtyping cannot be
  // proven. Both names may use '/' or '.' separators.
  bool is_subtype_of(const std::string& binary_name,
                     const std::string& ancestor_binary_name) const;
  // Is `binary_name` java/lang/Throwable or a subclass of it?
  bool is_exception_type(const std::string& binary_name) const;
  // Stable id for IR call_binding nodes: "bind<N>:member" (sema stub
  // compatibility; N is the class insertion index).
  std::string binding_id(const ClassRecord& cls,
                         const std::string& member_name) const;
  size_t size() const { return classes_.size(); }

  // ---- Exception -> error-code mapping (stage-3 W2, design §3.5) ----
  // Merged from all validated .d.t files' @异常映射 declarations (the
  // validator commits them; duplicates across files are DT-226). The
  // generic code for an unmapped exception is 1: the stage-1 §4.5
  // convention already used by td_runtime.c's td_jni_check_exception
  // (td_set_last_jni_error(1)) and td_jni_describe_exception.
  static constexpr int32_t kGenericExceptionErrorCode = 1;
  struct ExceptionMapping {
    std::string exception_binary_name;  // e.g. "java/io/IOException"
    int32_t error_code = 0;
  };
  // Error code for `binary_name`, or kGenericExceptionErrorCode when
  // the exception has no mapping. `binary_name` may use '/' or '.'
  // separators (both spellings are normalised before lookup).
  int32_t exception_error_code(const std::string& binary_name) const;
  // True when `binary_name` has an explicit mapping.
  bool has_exception_mapping(const std::string& binary_name) const;
  const std::vector<ExceptionMapping>& exception_mappings() const {
    return exception_mappings_;
  }
  // Append one file's mappings (called by dt_validator after the file
  // validates; the validator has already checked duplicates).
  void add_exception_mappings(
      const std::vector<ExceptionMapping>& mappings) {
    exception_mappings_.insert(exception_mappings_.end(), mappings.begin(),
                               mappings.end());
  }

  // Chinese-name reverse indexes (filled by dt_validator, §5.6).
  // Mutable so the validator can fill them through a const table ref.
  std::unordered_map<std::string, size_t> by_chinese_class_name;
  std::unordered_map<std::string, std::pair<size_t, size_t>>
      by_chinese_member_name;

  const std::vector<ClassRecord>& classes() const { return classes_; }
  size_t class_count() const { return classes_.size(); }

  // R.txt tables read from each AAR, in load order (§5.7).
  std::vector<RTable> rtables;

  // Per-AAR resource inputs (R.txt + res/ files + package), in load
  // order (W8, design §6.2). JARs (incl. the platform android.jar)
  // contribute nothing here.
  std::vector<AarResources> aar_resources;

  // Merged resource pool, attached by the driver after load (W8):
  // sema / both backends / packaging share it. Null when no AAR was
  // loaded (or the driver did not attach one).
  void set_resource_pool(std::shared_ptr<ResourcePool> pool) {
    resource_pool_ = std::move(pool);
  }
  const ResourcePool* resource_pool() const { return resource_pool_.get(); }
  // D-INT-129: shared ownership of the pool (the driver passes it to
  // Packaging::set_resource_pool, which is separate from the C5
  // bindings — see packaging.h).
  std::shared_ptr<ResourcePool> resource_pool_shared() const {
    return resource_pool_;
  }
  bool has_resources() const {
    return resource_pool_ != nullptr && !resource_pool_->empty();
  }

  // Insert one parsed class (used by Load and by tests). Handles the
  // duplicate-class rule; returns false + diagnostic on conflict.
  // The (class, method, descriptor) index is updated incrementally for
  // the new class only (W9: a full rebuild per insert was O(n^2) and
  // made the 5,981-class android.jar take 222 s to load).
  bool AddParsedClass(const ParsedClass& parsed, SourceRef source,
                      const BindingOptions& opts, Diagnostics& diags);

 private:
  std::vector<ClassRecord> classes_;
  std::unordered_map<std::string, size_t> by_binary_name_;
  std::unordered_map<std::string, std::pair<size_t, size_t>> by_method_key_;
  // Exception -> error-code mappings from validated .d.t files.
  std::vector<ExceptionMapping> exception_mappings_;
  // Merged resource pool (W8; attached by the driver, see above).
  std::shared_ptr<ResourcePool> resource_pool_;

  static std::string MethodKey(const std::string& cls, const std::string& name,
                               const std::string& desc);
};

}  // namespace tiedirect
