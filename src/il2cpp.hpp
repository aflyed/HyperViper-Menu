// SPDX-License-Identifier: GPL-3.0-or-later
// Small wrapper over the C functions libil2cpp.so exports. Only exported functions are
// used, never internal struct layouts, because those change between Unity versions.
// The exceptions are MethodInfo's first fields, which hold the compiled method's address.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>
#include <string_view>

struct Il2CppClass;
struct Il2CppObject;
struct FieldInfo;
struct MethodInfo { void* methodPointer; };

namespace il2cpp {

using Lookup = void* (*)(char const* symbol);
bool init(Lookup lookup);

// For code running on a thread the game didn't create.
bool runtimeReady();
void* attachThread();
void detachThread(void* thread);

// Lookups log what is missing and return null.
Il2CppClass* findClass(char const* image, char const* ns, char const* name);
// `params` are full type names, e.g. {"UnityEngine.Vector3"}. They pick the right overload.
MethodInfo const* findMethod(Il2CppClass* c, char const* name,
                             std::initializer_list<std::string_view> params = {});
FieldInfo* findField(Il2CppClass* c, char const* name);
// Quiet lookups for optional probes: no log when missing, walks parent classes.
MethodInfo const* findMethodQuiet(Il2CppClass* c, char const* name);  // no parameters
FieldInfo* findFieldQuiet(Il2CppClass* c, char const* name);
Il2CppClass* classOf(Il2CppObject* object);
std::string className(Il2CppClass* c);
// True when `c` is `base` or a class derived from it. Used before passing a game object to a method.
bool classIsOrDerivesFrom(Il2CppClass* c, Il2CppClass* base);
// Optional probes for game builds that rename classes or change method signatures.
Il2CppClass* findClassQuiet(char const* image, char const* ns, char const* name);
std::vector<MethodInfo const*> findMethodsQuiet(Il2CppClass* c, char const* name);
std::vector<MethodInfo const*> allMethods(Il2CppClass* c);
std::vector<MethodInfo const*> declaredMethods(Il2CppClass* c);
std::vector<FieldInfo*> allFields(Il2CppClass* c);
std::vector<Il2CppClass*> classesInImage(char const* image);
std::string methodName(MethodInfo const* m);
std::string returnType(MethodInfo const* m);
std::vector<std::string> paramTypes(MethodInfo const* m);
bool methodIsStatic(MethodInfo const* m, bool* known = nullptr);
bool fieldIsStatic(FieldInfo* f, bool* known = nullptr);
std::string fieldTypeName(FieldInfo* f);
std::string fieldName(FieldInfo* f);

struct Result { bool ok; Il2CppObject* value; };
// Calls a method and catches C# exceptions. `virt` calls the object's own override.
Result invoke(MethodInfo const* m, Il2CppObject* self, void** args = nullptr, bool virt = false);

// A System.Single[] holding `count` samples scaled to -1..1.
Il2CppObject* newFloatArray(int16_t const* samples, size_t count);
Il2CppObject* newFloatSamples(float const* samples, size_t count);
std::vector<float> readFloatArray(Il2CppObject* array);
// C# arrays of simple values, such as Vector3[]
Il2CppObject* newArray(Il2CppClass* element, size_t count);
void* arrayData(Il2CppObject* array);
size_t arrayLength(Il2CppObject* array);
void writeField(Il2CppObject* obj, FieldInfo* f, void* value);
void readField(Il2CppObject* obj, FieldInfo* f, void* out);
Il2CppObject* readStaticObject(FieldInfo* f);
// Sends calls to a virtual or interface method of this class to `hook`. Returns the original code, or null.
// Call it only after the game has made an object of this class.
void* replaceVirtual(Il2CppClass* c, MethodInfo const* m, void* hook);
// Sends calls that Unity itself makes to a method, such as LateUpdate, to `hook`. `original` is set first.
void replaceMessage(MethodInfo const* m, void* hook, void** original);
void* unboxRaw(Il2CppObject* boxed);
Il2CppObject* newObject(Il2CppClass* c);
Il2CppObject* newString(std::string const& s);
std::string toString(Il2CppObject* str);
Il2CppObject* typeObject(Il2CppClass* c);

template <class T>
std::optional<T> unbox(Result r) {
    if (!r.ok || !r.value) return std::nullopt;
    return *static_cast<T*>(unboxRaw(r.value));
}

// Keeps a C# object alive while C++ holds it.
class Ref {
public:
    Ref() = default;
    explicit Ref(Il2CppObject* o);
    Ref(Ref&& o) noexcept : handle_(o.handle_) { o.handle_ = 0; }
    Ref& operator=(Ref&& o) noexcept;
    ~Ref() { reset(); }
    void reset();
    Il2CppObject* get() const;

private:
    uintptr_t handle_ = 0;  // 32-bit in older Unity versions, pointer-sized in newer ones
};

}  // namespace il2cpp
