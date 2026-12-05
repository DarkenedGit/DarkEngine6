#pragma once

namespace Dark
{

    class EditorRegistry;

    // Sample inspectors stay in the exe. typeName is the behavior name.
    void registerSandboxInspectors(EditorRegistry& registry, void* user);

} // namespace Dark
