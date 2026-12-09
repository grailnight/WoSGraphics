@echo off
rem Compiles Vulkan 1.3 Compute shaders (HLSL -> SPIR-V) into WoS_DLSS\bin\shaders.
rem Requires Vulkan SDK (dxc.exe with SPIR-V support): winget install KhronosGroup.VulkanSDK
setlocal
set "HERE=%~dp0"
set "DXC="
if defined VULKAN_SDK if exist "%VULKAN_SDK%\Bin\dxc.exe" set "DXC=%VULKAN_SDK%\Bin\dxc.exe"
if not defined DXC for /d %%D in ("C:\VulkanSDK\*") do if exist "%%D\Bin\dxc.exe" set "DXC=%%D\Bin\dxc.exe"
if not defined DXC (
    echo Vulkan SDK dxc.exe not found. Install it with: winget install KhronosGroup.VulkanSDK
    exit /b 1
)
if not exist "%HERE%bin\shaders" mkdir "%HERE%bin\shaders"
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\hiz_downsample.spv" "%HERE%shaders\hiz_downsample.hlsl"
if errorlevel 1 exit /b %errorlevel%
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\froxel_inject.spv" "%HERE%shaders\froxel_inject.hlsl"
if errorlevel 1 exit /b %errorlevel%
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\froxel_integrate.spv" "%HERE%shaders\froxel_integrate.hlsl"
if errorlevel 1 exit /b %errorlevel%
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\bloom_down.spv" "%HERE%shaders\bloom_down.hlsl"
if errorlevel 1 exit /b %errorlevel%
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\bloom_up.spv" "%HERE%shaders\bloom_up.hlsl"
if errorlevel 1 exit /b %errorlevel%
"%DXC%" -spirv -fspv-target-env=vulkan1.3 -T cs_6_0 -E main -O3 -Fo "%HERE%bin\shaders\cas.spv" "%HERE%shaders\cas.hlsl"
if errorlevel 1 exit /b %errorlevel%
echo Compiled Vulkan 1.3 Compute shaders into %HERE%bin\shaders
exit /b 0
