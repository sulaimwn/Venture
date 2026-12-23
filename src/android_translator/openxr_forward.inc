// Written from src/runtime/hle/openxr/generated/declarations.inc: each call as it is, to the device's library.
XrResult xrAcquireSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* acquireInfo, uint32_t* index) { FORWARD(xrAcquireSwapchainImage, (swapchain, acquireInfo, index)) }
XrResult xrApplyHapticFeedback(XrSession session, const XrHapticActionInfo* hapticActionInfo, const XrHapticBaseHeader* hapticFeedback) { FORWARD(xrApplyHapticFeedback, (session, hapticActionInfo, hapticFeedback)) }
XrResult xrAttachSessionActionSets(XrSession session, const XrSessionActionSetsAttachInfo* attachInfo) { FORWARD(xrAttachSessionActionSets, (session, attachInfo)) }
XrResult xrBeginFrame(XrSession session, const XrFrameBeginInfo* frameBeginInfo) { FORWARD(xrBeginFrame, (session, frameBeginInfo)) }
XrResult xrBeginSession(XrSession session, const XrSessionBeginInfo* beginInfo) { FORWARD(xrBeginSession, (session, beginInfo)) }
XrResult xrCreateAction(XrActionSet actionSet, const XrActionCreateInfo* createInfo, XrAction* action) { FORWARD(xrCreateAction, (actionSet, createInfo, action)) }
XrResult xrCreateActionSet(XrInstance instance, const XrActionSetCreateInfo* createInfo, XrActionSet* actionSet) { FORWARD(xrCreateActionSet, (instance, createInfo, actionSet)) }
XrResult xrCreateActionSpace(XrSession session, const XrActionSpaceCreateInfo* createInfo, XrSpace* space) { FORWARD(xrCreateActionSpace, (session, createInfo, space)) }
XrResult xrCreateDebugUtilsMessengerEXT(XrInstance instance, const XrDebugUtilsMessengerCreateInfoEXT* createInfo, XrDebugUtilsMessengerEXT* messenger) { FORWARD(xrCreateDebugUtilsMessengerEXT, (instance, createInfo, messenger)) }
XrResult xrCreateFoveationProfileFB(XrSession session, const XrFoveationProfileCreateInfoFB* createInfo, XrFoveationProfileFB* profile) { FORWARD(xrCreateFoveationProfileFB, (session, createInfo, profile)) }
XrResult xrCreateGeometryInstanceFB(XrSession session, const XrGeometryInstanceCreateInfoFB* createInfo, XrGeometryInstanceFB* outGeometryInstance) { FORWARD(xrCreateGeometryInstanceFB, (session, createInfo, outGeometryInstance)) }
XrResult xrCreateHandTrackerEXT(XrSession session, const XrHandTrackerCreateInfoEXT* createInfo, XrHandTrackerEXT* handTracker) { FORWARD(xrCreateHandTrackerEXT, (session, createInfo, handTracker)) }
XrResult xrCreatePassthroughColorLutMETA(XrPassthroughFB passthrough, const XrPassthroughColorLutCreateInfoMETA* createInfo, XrPassthroughColorLutMETA* colorLut) { FORWARD(xrCreatePassthroughColorLutMETA, (passthrough, createInfo, colorLut)) }
XrResult xrCreatePassthroughFB(XrSession session, const XrPassthroughCreateInfoFB* createInfo, XrPassthroughFB* outPassthrough) { FORWARD(xrCreatePassthroughFB, (session, createInfo, outPassthrough)) }
XrResult xrCreatePassthroughLayerFB(XrSession session, const XrPassthroughLayerCreateInfoFB* createInfo, XrPassthroughLayerFB* outLayer) { FORWARD(xrCreatePassthroughLayerFB, (session, createInfo, outLayer)) }
XrResult xrCreateReferenceSpace(XrSession session, const XrReferenceSpaceCreateInfo* createInfo, XrSpace* space) { FORWARD(xrCreateReferenceSpace, (session, createInfo, space)) }
XrResult xrCreateSpatialAnchorFB(XrSession session, const XrSpatialAnchorCreateInfoFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrCreateSpatialAnchorFB, (session, info, requestId)) }
XrResult xrCreateSwapchain(XrSession session, const XrSwapchainCreateInfo* createInfo, XrSwapchain* swapchain) { FORWARD(xrCreateSwapchain, (session, createInfo, swapchain)) }
XrResult xrCreateTriangleMeshFB(XrSession session, const XrTriangleMeshCreateInfoFB* createInfo, XrTriangleMeshFB* outTriangleMesh) { FORWARD(xrCreateTriangleMeshFB, (session, createInfo, outTriangleMesh)) }
XrResult xrCreateVulkanDeviceKHR(XrInstance instance, const XrVulkanDeviceCreateInfoKHR* createInfo, VkDevice* vulkanDevice, VkResult* vulkanResult) { FORWARD(xrCreateVulkanDeviceKHR, (instance, createInfo, vulkanDevice, vulkanResult)) }
XrResult xrCreateVulkanInstanceKHR(XrInstance instance, const XrVulkanInstanceCreateInfoKHR* createInfo, VkInstance* vulkanInstance, VkResult* vulkanResult) { FORWARD(xrCreateVulkanInstanceKHR, (instance, createInfo, vulkanInstance, vulkanResult)) }
XrResult xrDestroyAction(XrAction action) { FORWARD(xrDestroyAction, (action)) }
XrResult xrDestroyActionSet(XrActionSet actionSet) { FORWARD(xrDestroyActionSet, (actionSet)) }
XrResult xrDestroyDebugUtilsMessengerEXT(XrDebugUtilsMessengerEXT messenger) { FORWARD(xrDestroyDebugUtilsMessengerEXT, (messenger)) }
XrResult xrDestroyFoveationProfileFB(XrFoveationProfileFB profile) { FORWARD(xrDestroyFoveationProfileFB, (profile)) }
XrResult xrDestroyGeometryInstanceFB(XrGeometryInstanceFB instance) { FORWARD(xrDestroyGeometryInstanceFB, (instance)) }
XrResult xrDestroyHandTrackerEXT(XrHandTrackerEXT handTracker) { FORWARD(xrDestroyHandTrackerEXT, (handTracker)) }
XrResult xrDestroyInstance(XrInstance instance) { FORWARD(xrDestroyInstance, (instance)) }
XrResult xrDestroyPassthroughColorLutMETA(XrPassthroughColorLutMETA colorLut) { FORWARD(xrDestroyPassthroughColorLutMETA, (colorLut)) }
XrResult xrDestroyPassthroughFB(XrPassthroughFB passthrough) { FORWARD(xrDestroyPassthroughFB, (passthrough)) }
XrResult xrDestroyPassthroughLayerFB(XrPassthroughLayerFB layer) { FORWARD(xrDestroyPassthroughLayerFB, (layer)) }
XrResult xrDestroySession(XrSession session) { FORWARD(xrDestroySession, (session)) }
XrResult xrDestroySpace(XrSpace space) { FORWARD(xrDestroySpace, (space)) }
XrResult xrDestroySwapchain(XrSwapchain swapchain) { FORWARD(xrDestroySwapchain, (swapchain)) }
XrResult xrDestroyTriangleMeshFB(XrTriangleMeshFB mesh) { FORWARD(xrDestroyTriangleMeshFB, (mesh)) }
XrResult xrDiscoverSpacesMETA(XrSession session, const XrSpaceDiscoveryInfoMETA* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrDiscoverSpacesMETA, (session, info, requestId)) }
XrResult xrEndFrame(XrSession session, const XrFrameEndInfo* frameEndInfo) { FORWARD(xrEndFrame, (session, frameEndInfo)) }
XrResult xrEndSession(XrSession session) { FORWARD(xrEndSession, (session)) }
XrResult xrEnumerateApiLayerProperties(uint32_t propertyCapacityInput, uint32_t* propertyCountOutput, XrApiLayerProperties* properties) { FORWARD(xrEnumerateApiLayerProperties, (propertyCapacityInput, propertyCountOutput, properties)) }
XrResult xrEnumerateBoundSourcesForAction(XrSession session, const XrBoundSourcesForActionEnumerateInfo* enumerateInfo, uint32_t sourceCapacityInput, uint32_t* sourceCountOutput, XrPath* sources) { FORWARD(xrEnumerateBoundSourcesForAction, (session, enumerateInfo, sourceCapacityInput, sourceCountOutput, sources)) }
XrResult xrEnumerateColorSpacesFB(XrSession session, uint32_t colorSpaceCapacityInput, uint32_t* colorSpaceCountOutput, XrColorSpaceFB* colorSpaces) { FORWARD(xrEnumerateColorSpacesFB, (session, colorSpaceCapacityInput, colorSpaceCountOutput, colorSpaces)) }
XrResult xrEnumerateDisplayRefreshRatesFB(XrSession session, uint32_t displayRefreshRateCapacityInput, uint32_t* displayRefreshRateCountOutput, float* displayRefreshRates) { FORWARD(xrEnumerateDisplayRefreshRatesFB, (session, displayRefreshRateCapacityInput, displayRefreshRateCountOutput, displayRefreshRates)) }
XrResult xrEnumerateEnvironmentBlendModes(XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfigurationType, uint32_t environmentBlendModeCapacityInput, uint32_t* environmentBlendModeCountOutput, XrEnvironmentBlendMode* environmentBlendModes) { FORWARD(xrEnumerateEnvironmentBlendModes, (instance, systemId, viewConfigurationType, environmentBlendModeCapacityInput, environmentBlendModeCountOutput, environmentBlendModes)) }
XrResult xrEnumerateInstanceExtensionProperties(const char* layerName, uint32_t propertyCapacityInput, uint32_t* propertyCountOutput, XrExtensionProperties* properties) { FORWARD(xrEnumerateInstanceExtensionProperties, (layerName, propertyCapacityInput, propertyCountOutput, properties)) }
XrResult xrEnumeratePerformanceMetricsCounterPathsMETA(XrInstance instance, uint32_t counterPathCapacityInput, uint32_t* counterPathCountOutput, XrPath* counterPaths) { FORWARD(xrEnumeratePerformanceMetricsCounterPathsMETA, (instance, counterPathCapacityInput, counterPathCountOutput, counterPaths)) }
XrResult xrEnumerateReferenceSpaces(XrSession session, uint32_t spaceCapacityInput, uint32_t* spaceCountOutput, XrReferenceSpaceType* spaces) { FORWARD(xrEnumerateReferenceSpaces, (session, spaceCapacityInput, spaceCountOutput, spaces)) }
XrResult xrEnumerateSpaceSupportedComponentsFB(XrSpace space, uint32_t componentTypeCapacityInput, uint32_t* componentTypeCountOutput, XrSpaceComponentTypeFB* componentTypes) { FORWARD(xrEnumerateSpaceSupportedComponentsFB, (space, componentTypeCapacityInput, componentTypeCountOutput, componentTypes)) }
XrResult xrEnumerateSwapchainFormats(XrSession session, uint32_t formatCapacityInput, uint32_t* formatCountOutput, int64_t* formats) { FORWARD(xrEnumerateSwapchainFormats, (session, formatCapacityInput, formatCountOutput, formats)) }
XrResult xrEnumerateSwapchainImages(XrSwapchain swapchain, uint32_t imageCapacityInput, uint32_t* imageCountOutput, XrSwapchainImageBaseHeader* images) { FORWARD(xrEnumerateSwapchainImages, (swapchain, imageCapacityInput, imageCountOutput, images)) }
XrResult xrEnumerateViewConfigurationViews(XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfigurationType, uint32_t viewCapacityInput, uint32_t* viewCountOutput, XrViewConfigurationView* views) { FORWARD(xrEnumerateViewConfigurationViews, (instance, systemId, viewConfigurationType, viewCapacityInput, viewCountOutput, views)) }
XrResult xrEnumerateViewConfigurations(XrInstance instance, XrSystemId systemId, uint32_t viewConfigurationTypeCapacityInput, uint32_t* viewConfigurationTypeCountOutput, XrViewConfigurationType* viewConfigurationTypes) { FORWARD(xrEnumerateViewConfigurations, (instance, systemId, viewConfigurationTypeCapacityInput, viewConfigurationTypeCountOutput, viewConfigurationTypes)) }
XrResult xrEraseSpaceFB(XrSession session, const XrSpaceEraseInfoFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrEraseSpaceFB, (session, info, requestId)) }
XrResult xrGeometryInstanceSetTransformFB(XrGeometryInstanceFB instance, const XrGeometryInstanceTransformFB* transformation) { FORWARD(xrGeometryInstanceSetTransformFB, (instance, transformation)) }
XrResult xrGetActionStateBoolean(XrSession session, const XrActionStateGetInfo* getInfo, XrActionStateBoolean* state) { FORWARD(xrGetActionStateBoolean, (session, getInfo, state)) }
XrResult xrGetActionStateFloat(XrSession session, const XrActionStateGetInfo* getInfo, XrActionStateFloat* state) { FORWARD(xrGetActionStateFloat, (session, getInfo, state)) }
XrResult xrGetActionStatePose(XrSession session, const XrActionStateGetInfo* getInfo, XrActionStatePose* state) { FORWARD(xrGetActionStatePose, (session, getInfo, state)) }
XrResult xrGetActionStateVector2f(XrSession session, const XrActionStateGetInfo* getInfo, XrActionStateVector2f* state) { FORWARD(xrGetActionStateVector2f, (session, getInfo, state)) }
XrResult xrGetCurrentInteractionProfile(XrSession session, XrPath topLevelUserPath, XrInteractionProfileState* interactionProfile) { FORWARD(xrGetCurrentInteractionProfile, (session, topLevelUserPath, interactionProfile)) }
XrResult xrGetDeviceSampleRateFB(XrSession session, const XrHapticActionInfo* hapticActionInfo, XrDevicePcmSampleRateGetInfoFB* deviceSampleRate) { FORWARD(xrGetDeviceSampleRateFB, (session, hapticActionInfo, deviceSampleRate)) }
XrResult xrGetDisplayRefreshRateFB(XrSession session, float* displayRefreshRate) { FORWARD(xrGetDisplayRefreshRateFB, (session, displayRefreshRate)) }
XrResult xrGetHandMeshFB(XrHandTrackerEXT handTracker, XrHandTrackingMeshFB* mesh) { FORWARD(xrGetHandMeshFB, (handTracker, mesh)) }
XrResult xrGetInputSourceLocalizedName(XrSession session, const XrInputSourceLocalizedNameGetInfo* getInfo, uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer) { FORWARD(xrGetInputSourceLocalizedName, (session, getInfo, bufferCapacityInput, bufferCountOutput, buffer)) }
XrResult xrGetInstanceProperties(XrInstance instance, XrInstanceProperties* instanceProperties) { FORWARD(xrGetInstanceProperties, (instance, instanceProperties)) }
XrResult xrGetPerformanceMetricsStateMETA(XrSession session, XrPerformanceMetricsStateMETA* state) { FORWARD(xrGetPerformanceMetricsStateMETA, (session, state)) }
XrResult xrGetRecommendedLayerResolutionMETA(XrSession session, const XrRecommendedLayerResolutionGetInfoMETA* info, XrRecommendedLayerResolutionMETA* resolution) { FORWARD(xrGetRecommendedLayerResolutionMETA, (session, info, resolution)) }
XrResult xrGetReferenceSpaceBoundsRect(XrSession session, XrReferenceSpaceType referenceSpaceType, XrExtent2Df* bounds) { FORWARD(xrGetReferenceSpaceBoundsRect, (session, referenceSpaceType, bounds)) }
XrResult xrGetSpaceBoundary2DFB(XrSession session, XrSpace space, XrBoundary2DFB* boundary2DOutput) { FORWARD(xrGetSpaceBoundary2DFB, (session, space, boundary2DOutput)) }
XrResult xrGetSpaceBoundingBox2DFB(XrSession session, XrSpace space, XrRect2Df* boundingBox2DOutput) { FORWARD(xrGetSpaceBoundingBox2DFB, (session, space, boundingBox2DOutput)) }
XrResult xrGetSpaceBoundingBox3DFB(XrSession session, XrSpace space, XrRect3DfFB* boundingBox3DOutput) { FORWARD(xrGetSpaceBoundingBox3DFB, (session, space, boundingBox3DOutput)) }
XrResult xrGetSpaceComponentStatusFB(XrSpace space, XrSpaceComponentTypeFB componentType, XrSpaceComponentStatusFB* status) { FORWARD(xrGetSpaceComponentStatusFB, (space, componentType, status)) }
XrResult xrGetSpaceContainerFB(XrSession session, XrSpace space, XrSpaceContainerFB* spaceContainerOutput) { FORWARD(xrGetSpaceContainerFB, (session, space, spaceContainerOutput)) }
XrResult xrGetSpaceRoomLayoutFB(XrSession session, XrSpace space, XrRoomLayoutFB* roomLayoutOutput) { FORWARD(xrGetSpaceRoomLayoutFB, (session, space, roomLayoutOutput)) }
XrResult xrGetSpaceSemanticLabelsFB(XrSession session, XrSpace space, XrSemanticLabelsFB* semanticLabelsOutput) { FORWARD(xrGetSpaceSemanticLabelsFB, (session, space, semanticLabelsOutput)) }
XrResult xrGetSpaceTriangleMeshMETA(XrSpace space, const XrSpaceTriangleMeshGetInfoMETA* getInfo, XrSpaceTriangleMeshMETA* triangleMeshOutput) { FORWARD(xrGetSpaceTriangleMeshMETA, (space, getInfo, triangleMeshOutput)) }
XrResult xrGetSpaceUuidFB(XrSpace space, XrUuidEXT* uuid) { FORWARD(xrGetSpaceUuidFB, (space, uuid)) }
XrResult xrGetSwapchainStateFB(XrSwapchain swapchain, XrSwapchainStateBaseHeaderFB* state) { FORWARD(xrGetSwapchainStateFB, (swapchain, state)) }
XrResult xrGetSystem(XrInstance instance, const XrSystemGetInfo* getInfo, XrSystemId* systemId) { FORWARD(xrGetSystem, (instance, getInfo, systemId)) }
XrResult xrGetSystemProperties(XrInstance instance, XrSystemId systemId, XrSystemProperties* properties) { FORWARD(xrGetSystemProperties, (instance, systemId, properties)) }
XrResult xrGetViewConfigurationProperties(XrInstance instance, XrSystemId systemId, XrViewConfigurationType viewConfigurationType, XrViewConfigurationProperties* configurationProperties) { FORWARD(xrGetViewConfigurationProperties, (instance, systemId, viewConfigurationType, configurationProperties)) }
XrResult xrGetVulkanDeviceExtensionsKHR(XrInstance instance, XrSystemId systemId, uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer) { FORWARD(xrGetVulkanDeviceExtensionsKHR, (instance, systemId, bufferCapacityInput, bufferCountOutput, buffer)) }
XrResult xrGetVulkanGraphicsDevice2KHR(XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR* getInfo, VkPhysicalDevice* vulkanPhysicalDevice) { FORWARD(xrGetVulkanGraphicsDevice2KHR, (instance, getInfo, vulkanPhysicalDevice)) }
XrResult xrGetVulkanGraphicsDeviceKHR(XrInstance instance, XrSystemId systemId, VkInstance vkInstance, VkPhysicalDevice* vkPhysicalDevice) { FORWARD(xrGetVulkanGraphicsDeviceKHR, (instance, systemId, vkInstance, vkPhysicalDevice)) }
XrResult xrGetVulkanGraphicsRequirements2KHR(XrInstance instance, XrSystemId systemId, XrGraphicsRequirementsVulkanKHR* graphicsRequirements) { FORWARD(xrGetVulkanGraphicsRequirements2KHR, (instance, systemId, graphicsRequirements)) }
XrResult xrGetVulkanGraphicsRequirementsKHR(XrInstance instance, XrSystemId systemId, XrGraphicsRequirementsVulkanKHR* graphicsRequirements) { FORWARD(xrGetVulkanGraphicsRequirementsKHR, (instance, systemId, graphicsRequirements)) }
XrResult xrGetVulkanInstanceExtensionsKHR(XrInstance instance, XrSystemId systemId, uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer) { FORWARD(xrGetVulkanInstanceExtensionsKHR, (instance, systemId, bufferCapacityInput, bufferCountOutput, buffer)) }
XrResult xrLocateHandJointsEXT(XrHandTrackerEXT handTracker, const XrHandJointsLocateInfoEXT* locateInfo, XrHandJointLocationsEXT* locations) { FORWARD(xrLocateHandJointsEXT, (handTracker, locateInfo, locations)) }
XrResult xrLocateSpace(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation* location) { FORWARD(xrLocateSpace, (space, baseSpace, time, location)) }
XrResult xrLocateSpaces(XrSession session, const XrSpacesLocateInfo* locateInfo, XrSpaceLocations* spaceLocations) { FORWARD(xrLocateSpaces, (session, locateInfo, spaceLocations)) }
XrResult xrLocateSpacesKHR(XrSession session, const XrSpacesLocateInfo* locateInfo, XrSpaceLocations* spaceLocations) { FORWARD(xrLocateSpacesKHR, (session, locateInfo, spaceLocations)) }
XrResult xrLocateViews(XrSession session, const XrViewLocateInfo* viewLocateInfo, XrViewState* viewState, uint32_t viewCapacityInput, uint32_t* viewCountOutput, XrView* views) { FORWARD(xrLocateViews, (session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views)) }
XrResult xrPassthroughLayerPauseFB(XrPassthroughLayerFB layer) { FORWARD(xrPassthroughLayerPauseFB, (layer)) }
XrResult xrPassthroughLayerResumeFB(XrPassthroughLayerFB layer) { FORWARD(xrPassthroughLayerResumeFB, (layer)) }
XrResult xrPassthroughLayerSetStyleFB(XrPassthroughLayerFB layer, const XrPassthroughStyleFB* style) { FORWARD(xrPassthroughLayerSetStyleFB, (layer, style)) }
XrResult xrPassthroughPauseFB(XrPassthroughFB passthrough) { FORWARD(xrPassthroughPauseFB, (passthrough)) }
XrResult xrPassthroughStartFB(XrPassthroughFB passthrough) { FORWARD(xrPassthroughStartFB, (passthrough)) }
XrResult xrPathToString(XrInstance instance, XrPath path, uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer) { FORWARD(xrPathToString, (instance, path, bufferCapacityInput, bufferCountOutput, buffer)) }
XrResult xrPerfSettingsSetPerformanceLevelEXT(XrSession session, XrPerfSettingsDomainEXT domain, XrPerfSettingsLevelEXT level) { FORWARD(xrPerfSettingsSetPerformanceLevelEXT, (session, domain, level)) }
XrResult xrPollEvent(XrInstance instance, XrEventDataBuffer* eventData) { FORWARD(xrPollEvent, (instance, eventData)) }
XrResult xrQueryPerformanceMetricsCounterMETA(XrSession session, XrPath counterPath, XrPerformanceMetricsCounterMETA* counter) { FORWARD(xrQueryPerformanceMetricsCounterMETA, (session, counterPath, counter)) }
XrResult xrQuerySpacesFB(XrSession session, const XrSpaceQueryInfoBaseHeaderFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrQuerySpacesFB, (session, info, requestId)) }
XrResult xrReleaseSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* releaseInfo) { FORWARD(xrReleaseSwapchainImage, (swapchain, releaseInfo)) }
XrResult xrRequestBoundaryVisibilityMETA(XrSession session, XrBoundaryVisibilityMETA boundaryVisibility) { FORWARD(xrRequestBoundaryVisibilityMETA, (session, boundaryVisibility)) }
XrResult xrRequestDisplayRefreshRateFB(XrSession session, float displayRefreshRate) { FORWARD(xrRequestDisplayRefreshRateFB, (session, displayRefreshRate)) }
XrResult xrRequestExitSession(XrSession session) { FORWARD(xrRequestExitSession, (session)) }
XrResult xrRequestSceneCaptureFB(XrSession session, const XrSceneCaptureRequestInfoFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrRequestSceneCaptureFB, (session, info, requestId)) }
XrResult xrResultToString(XrInstance instance, XrResult value, char buffer[XR_MAX_RESULT_STRING_SIZE]) { FORWARD(xrResultToString, (instance, value, buffer)) }
XrResult xrRetrieveSpaceDiscoveryResultsMETA(XrSession session, XrAsyncRequestIdFB requestId, XrSpaceDiscoveryResultsMETA* results) { FORWARD(xrRetrieveSpaceDiscoveryResultsMETA, (session, requestId, results)) }
XrResult xrRetrieveSpaceQueryResultsFB(XrSession session, XrAsyncRequestIdFB requestId, XrSpaceQueryResultsFB* results) { FORWARD(xrRetrieveSpaceQueryResultsFB, (session, requestId, results)) }
XrResult xrSaveSpaceFB(XrSession session, const XrSpaceSaveInfoFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrSaveSpaceFB, (session, info, requestId)) }
XrResult xrSessionBeginDebugUtilsLabelRegionEXT(XrSession session, const XrDebugUtilsLabelEXT* labelInfo) { FORWARD(xrSessionBeginDebugUtilsLabelRegionEXT, (session, labelInfo)) }
XrResult xrSessionEndDebugUtilsLabelRegionEXT(XrSession session) { FORWARD(xrSessionEndDebugUtilsLabelRegionEXT, (session)) }
XrResult xrSessionInsertDebugUtilsLabelEXT(XrSession session, const XrDebugUtilsLabelEXT* labelInfo) { FORWARD(xrSessionInsertDebugUtilsLabelEXT, (session, labelInfo)) }
XrResult xrSetColorSpaceFB(XrSession session, const XrColorSpaceFB colorSpace) { FORWARD(xrSetColorSpaceFB, (session, colorSpace)) }
XrResult xrSetDebugUtilsObjectNameEXT(XrInstance instance, const XrDebugUtilsObjectNameInfoEXT* nameInfo) { FORWARD(xrSetDebugUtilsObjectNameEXT, (instance, nameInfo)) }
XrResult xrSetPerformanceMetricsStateMETA(XrSession session, const XrPerformanceMetricsStateMETA* state) { FORWARD(xrSetPerformanceMetricsStateMETA, (session, state)) }
XrResult xrSetSpaceComponentStatusFB(XrSpace space, const XrSpaceComponentStatusSetInfoFB* info, XrAsyncRequestIdFB* requestId) { FORWARD(xrSetSpaceComponentStatusFB, (space, info, requestId)) }
XrResult xrStopHapticFeedback(XrSession session, const XrHapticActionInfo* hapticActionInfo) { FORWARD(xrStopHapticFeedback, (session, hapticActionInfo)) }
XrResult xrStringToPath(XrInstance instance, const char* pathString, XrPath* path) { FORWARD(xrStringToPath, (instance, pathString, path)) }
XrResult xrStructureTypeToString(XrInstance instance, XrStructureType value, char buffer[XR_MAX_STRUCTURE_NAME_SIZE]) { FORWARD(xrStructureTypeToString, (instance, value, buffer)) }
XrResult xrSubmitDebugUtilsMessageEXT(XrInstance instance, XrDebugUtilsMessageSeverityFlagsEXT messageSeverity, XrDebugUtilsMessageTypeFlagsEXT messageTypes, const XrDebugUtilsMessengerCallbackDataEXT* callbackData) { FORWARD(xrSubmitDebugUtilsMessageEXT, (instance, messageSeverity, messageTypes, callbackData)) }
XrResult xrSuggestInteractionProfileBindings(XrInstance instance, const XrInteractionProfileSuggestedBinding* suggestedBindings) { FORWARD(xrSuggestInteractionProfileBindings, (instance, suggestedBindings)) }
XrResult xrSyncActions(XrSession session, const XrActionsSyncInfo* syncInfo) { FORWARD(xrSyncActions, (session, syncInfo)) }
XrResult xrTriangleMeshBeginUpdateFB(XrTriangleMeshFB mesh) { FORWARD(xrTriangleMeshBeginUpdateFB, (mesh)) }
XrResult xrTriangleMeshBeginVertexBufferUpdateFB(XrTriangleMeshFB mesh, uint32_t* outVertexCount) { FORWARD(xrTriangleMeshBeginVertexBufferUpdateFB, (mesh, outVertexCount)) }
XrResult xrTriangleMeshEndUpdateFB(XrTriangleMeshFB mesh, uint32_t vertexCount, uint32_t triangleCount) { FORWARD(xrTriangleMeshEndUpdateFB, (mesh, vertexCount, triangleCount)) }
XrResult xrTriangleMeshEndVertexBufferUpdateFB(XrTriangleMeshFB mesh) { FORWARD(xrTriangleMeshEndVertexBufferUpdateFB, (mesh)) }
XrResult xrTriangleMeshGetIndexBufferFB(XrTriangleMeshFB mesh, uint32_t** outIndexBuffer) { FORWARD(xrTriangleMeshGetIndexBufferFB, (mesh, outIndexBuffer)) }
XrResult xrTriangleMeshGetVertexBufferFB(XrTriangleMeshFB mesh, XrVector3f** outVertexBuffer) { FORWARD(xrTriangleMeshGetVertexBufferFB, (mesh, outVertexBuffer)) }
XrResult xrUpdatePassthroughColorLutMETA(XrPassthroughColorLutMETA colorLut, const XrPassthroughColorLutUpdateInfoMETA* updateInfo) { FORWARD(xrUpdatePassthroughColorLutMETA, (colorLut, updateInfo)) }
XrResult xrUpdateSwapchainFB(XrSwapchain swapchain, const XrSwapchainStateBaseHeaderFB* state) { FORWARD(xrUpdateSwapchainFB, (swapchain, state)) }
XrResult xrWaitFrame(XrSession session, const XrFrameWaitInfo* frameWaitInfo, XrFrameState* frameState) { FORWARD(xrWaitFrame, (session, frameWaitInfo, frameState)) }
XrResult xrWaitSwapchainImage(XrSwapchain swapchain, const XrSwapchainImageWaitInfo* waitInfo) { FORWARD(xrWaitSwapchainImage, (swapchain, waitInfo)) }
