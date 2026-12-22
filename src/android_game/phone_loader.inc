    // Venture: a game adapted for a phone's screen carries its own runtime.
    if (void* phone = dlopen("libventure_phone_runtime.so", RTLD_NOW | RTLD_LOCAL)) {
        const auto negotiate =
            reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(dlsym(phone, "xrNegotiateLoaderRuntimeInterface"));
        XrNegotiateLoaderInfo loader_info = {};
        loader_info.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
        loader_info.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
        loader_info.structSize = sizeof(XrNegotiateLoaderInfo);
        loader_info.minInterfaceVersion = 1;
        loader_info.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
        loader_info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
        loader_info.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
        XrNegotiateRuntimeRequest runtime_info = {};
        runtime_info.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
        runtime_info.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
        runtime_info.structSize = sizeof(XrNegotiateRuntimeRequest);
        if (negotiate && XR_SUCCEEDED(negotiate(&loader_info, &runtime_info)) && runtime_info.getInstanceProcAddr) {
            GetInstance().reset(new RuntimeInterface(phone, runtime_info.getInstanceProcAddr));
            std::vector<XrExtensionProperties> properties;
            GetInstance()->GetInstanceExtensionProperties(properties);
            std::vector<std::string> names;
            for (const auto& property : properties) names.emplace_back(property.extensionName);
            GetInstance()->SetSupportedExtensions(names);
            LoaderLogger::LogInfoMessage(openxr_command, "RuntimeInterface::LoadRuntime using Venture's phone runtime");
            return XR_SUCCESS;
        }
        dlclose(phone);
    }

