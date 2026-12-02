// JVMS §4.3 descriptor parsing → JvmTypeRef tree (design §5.3 step 6).
// The same letter alphabet serves the native backend (JNI signatures)
// and the stage-2 DEX backend.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace tiedirect {

struct JvmTypeRef {
  enum class Kind {
    Void,
    Boolean,
    Byte,
    Char,
    Short,
    Int,
    Long,
    Float,
    Double,
    Object,
    Array
  };
  Kind kind = Kind::Void;
  std::string binary_name;  // Object: binary name, e.g. "java/lang/String"
  // Array: element type (shared so JvmTypeRef stays copyable).
  std::shared_ptr<JvmTypeRef> element;
  int array_dims = 0;  // Array: total dimensions (flattened)

  // Deep-equality on the descriptor level.
  bool Equals(const JvmTypeRef& other) const;
  // Re-render to canonical descriptor text, e.g. "[[Ljava/lang/String;".
  std::string ToDescriptor() const;
};

// Parse one field descriptor; on failure returns false and sets `error`
// to a human-readable reason (caller wraps it in BND-116).
bool ParseFieldDescriptor(const std::string& text, JvmTypeRef* out,
                          std::string* error);

// Parse a method descriptor into parameter types + return type.
bool ParseMethodDescriptor(const std::string& text,
                           std::vector<JvmTypeRef>* params, JvmTypeRef* ret,
                           std::string* error);

// Parse a generic Signature erasure check helper: erase a JVMS §4.7.9.1
// class/method signature to its plain descriptor form. Returns false when
// the signature is malformed (bracket mismatch, bad type variable ref).
bool EraseSignature(const std::string& sig, std::string* erased,
                    std::string* error);

// EraseSignature with outer (class-level) type variable bounds: a
// method signature may use a type variable declared on its class
// (`(TE;)V`); its erasure is the class bound, not Object. Method-level
// parameters shadow outer ones of the same name. (W9: 27 of the 65
// android.jar BND-118s were class-level type variables.)
bool EraseSignatureWithOuter(
    const std::string& sig,
    const std::map<std::string, std::string>& outer_bounds,
    std::string* erased, std::string* error);

// Parse the leading `<...>` formal type parameters of a class or method
// signature into name -> leftmost-bound-erasure (JLS §4.4: class bound
// if present, else first interface bound, else Object). Signatures
// without type parameters yield an empty map. Returns false when the
// parameter block is malformed.
bool ParseTypeVarBounds(const std::string& sig,
                        std::map<std::string, std::string>* bounds,
                        std::string* error);

}  // namespace tiedirect
