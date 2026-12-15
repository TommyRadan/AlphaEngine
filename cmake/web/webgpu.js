// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The WebGPU device of a web build with the WebGPU backend (cmake/webgpu.cmake
// links this library, with emdawnwebgpu). The browser answers a request for an
// adapter or a device only once the page yields, which the engine's start-up
// cannot, so the page requests both as it loads and holds main() back until it
// has them (a run dependency); the backend then imports the device
// (alpha_webgpu_import_device, rendering_engine/gpu/backend/webgpu/
// wgpu_device.cpp). The device has the optional features the engine uses that
// the adapter offers, and the desktop tier's limits, each clamped to the
// adapter's: a desktop browser's gives the whole tier, a phone's WebGPU's
// defaults or a little more, and the page logs the limits it gave up to the
// browser's console. Its uncaptured errors and its loss reach the engine's log
// as [ERR] lines (alpha_webgpu_report_error).
//
// Without WebGPU (no navigator.gpu, no adapter, a refused device) main() runs
// all the same, and the backend fails with the reason.

addToLibrary({
    $alphaWebgpu__deps: ['$addRunDependency', '$removeRunDependency'],
    $alphaWebgpu__postset: 'alphaWebgpu.request();',
    $alphaWebgpu: {
        device: null,
        problem: '',
        // The optional features the backend uses where the adapter has them.
        features: [
            'float32-filterable',
            'texture-compression-bc',
            'texture-compression-astc',
            'indirect-first-instance',
            'shader-f16',
            'texture-formats-tier1',
            'texture-formats-tier2',
        ],
        // The desktop tier's per-stage limits, a copy of
        // rendering_engine::gpu::webgpu_desktop_stage_limits
        // (rendering_engine/gpu/webgpu_limits.hpp), which a unit test holds
        // this to. The other limits stay at WebGPU's defaults.
        desktopStageLimits: {
            maxSampledTexturesPerShaderStage: 48,
            maxSamplersPerShaderStage: 16,
            maxStorageBuffersPerShaderStage: 10,
            maxStorageTexturesPerShaderStage: 8,
            maxUniformBuffersPerShaderStage: 12,
        },
        request: () => {
            // A worker of a threaded build, or Node (the unit tests), has no
            // device to request.
            if ((typeof ENVIRONMENT_IS_PTHREAD != 'undefined' && ENVIRONMENT_IS_PTHREAD) ||
                typeof navigator == 'undefined' || !navigator.gpu) {
                alphaWebgpu.problem = 'the browser has no WebGPU (navigator.gpu)';
                return;
            }
            addRunDependency('alpha_webgpu');
            (async () => {
                try {
                    const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
                    if (!adapter) {
                        alphaWebgpu.problem = 'the browser gave no WebGPU adapter';
                    } else {
                        const requiredFeatures = alphaWebgpu.features.filter((feature) => adapter.features.has(feature));
                        // Each of the tier's limits, or the adapter's where it
                        // has less (never below WebGPU's default).
                        const desktop = alphaWebgpu.desktopStageLimits;
                        const requiredLimits = {};
                        const short = [];
                        for (const name of Object.keys(desktop)) {
                            requiredLimits[name] = Math.min(desktop[name], adapter.limits[name]);
                            if (requiredLimits[name] < desktop[name]) {
                                short.push(name + ' ' + requiredLimits[name] + ' of ' + desktop[name]);
                            }
                        }
                        if (short.length > 0) {
                            console.warn('AlphaEngine: the WebGPU adapter has less than the desktop tier: ' +
                                         short.join(', '));
                        }
                        try {
                            alphaWebgpu.device = await adapter.requestDevice({ requiredFeatures, requiredLimits });
                        } catch (error) {
                            // A limit the browser lists but will not grant: the
                            // defaults instead.
                            console.warn('AlphaEngine: the WebGPU device refused the desktop tier (' + error +
                                         '); asking for WebGPU\'s default limits');
                            alphaWebgpu.device = await adapter.requestDevice({ requiredFeatures });
                        }
                    }
                } catch (error) {
                    alphaWebgpu.problem = 'the WebGPU device request failed: ' + error;
                }
                removeRunDependency('alpha_webgpu');
            })();
        },
    },

    alpha_webgpu_import_device__deps: [
        '$alphaWebgpu', '$stringToNewUTF8', 'importJsDevice', 'free', 'alpha_webgpu_report_error',
    ],
    alpha_webgpu_import_device: () => {
        const report = (message) => {
            const text = stringToNewUTF8(message);
            _alpha_webgpu_report_error(text);
            _free(text);
        };
        const device = alphaWebgpu.device;
        if (!device) {
            if (alphaWebgpu.problem) {
                report(alphaWebgpu.problem);
            }
            return 0;
        }
        device.addEventListener('uncapturederror', (event) => report(event.error.message));
        device.lost.then((info) => {
            if (info.reason !== 'destroyed') {
                report('the device was lost: ' + info.message);
            }
        });
        return _importJsDevice(device);
    },
});
