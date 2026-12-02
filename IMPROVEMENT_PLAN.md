# WoSGraphics — План дальнейших улучшений (Roadmap)

Документ составлен по результатам полного аудита шейдеров и C++-рантайма. Задачи сгруппированы по фазам от самых быстрых и безопасных побед к архитектурному прорыву.

---

## Фаза 0 — Сборка и проверка уже внесённых изменений (`f90350c`)

Перед началом новых задач нужно скомпилировать и проверить текущий коммит `f90350c` на Windows-машине:

1. **Перекомпилировать шейдеры:**
   ```powershell
   fxc /T ps_3_0 /E main /O3 /Fo WoS_Deferred/full_deferred/deferred_resolve.cso WoS_Deferred/full_deferred/deferred_resolve.hlsl
   fxc /T ps_3_0 /E main /O3 /Fo WoS_Deferred/full_deferred/deferred_rain_ssr.cso WoS_Deferred/full_deferred/deferred_rain_ssr.hlsl
   fxc /T ps_3_0 /E main /O3 /Fo WoS_Deferred/full_deferred/deferred_volumetric.cso WoS_Deferred/full_deferred/deferred_volumetric.hlsl
   fxc /T ps_3_0 /E main /O3 /Fo WoS_Water/ssr/water_ssr.cso WoS_Water/ssr/water_ssr.hlsl
   ```
   Также пересобрать `WoS_Deferred/sky_ibl/sky_shader.generated.h` вашим скриптом сборки `sky_ibl` (чтобы в DLL попал обновлённый `sky_resolve.hlsl` с поддержкой влажности дождя).

2. **Пересобрать `winmm.dll` и проверить установку:**
   ```powershell
   powershell -File WoS_Deferred/full_deferred_staged/build_integration.ps1
   python WoS_Deferred/full_deferred_staged/verify_install.py
   ```

3. **Критерии приёмки (через `control.py` и `full_deferred_status.json`):**
   - `failures == 0`, `geometry_replays == 0`, `eligibility_cache.mismatches == 0` (проверка нового трекинга VS).
   - Заметное снижение `eligibility_cache.invalidations` (после удаления `D3DSBT_ALL` из `BeginBatch`).
   - Отражения в лужах (`deferred_rain_ssr.cso`) показывают освещённые здания, фонари и небо.
   - В дождь в тени мокрые поверхности и костюм Паука отражают небо (`sky_resolve.hlsl`).
   - `test_taa.cpp` проходит без ошибок.

---

## Фаза 1 — Распил `deferred_resolve.hlsl` + Temporal PCSS (главный прирост GPU FPS)

**Проблема:** `deferred_resolve.hlsl` всё ещё объединяет в одном SM3.0-проходе PCSS (12+16 тапов), Contact Shadows (до 32 шагов), Cloud Shadows и цикл освещения (солнце + до 8 точечных источников). Из-за лимита в 32 временных регистра SM3.0 падает GPU occupancy, а параметры материала/BRDF (`WoSClassRow`, `roughness`, `albedo`, `f0`, `metal`, `fv`) пересчитываются заново для каждого источника света.

### Задачи
1. **Вынести Sun Visibility в отдельный проход `WoS_Deferred/full_deferred/deferred_sun_visibility.hlsl` → `R16F` (или `G16R16F`):**
   - Считает `CascadeShadow` (PCSS), `ContactShadow` и `WoSCloudShadow` один раз для солнца.
   - Записывает `(sunVisibility, cloudTransmittance)` (или единый множитель солнца) в полноразмерный `G16R16F` буфер.
   - `deferred_resolve.hlsl` просто читает этот буфер одной выборкой (`tex2D`).
2. **Кэшировать параметры BRDF 1 раз на пиксель в `deferred_resolve.hlsl`:**
   - После выноса PCSS и Contact Shadows освобождается ~12+ временных регистров.
   - Вынести вычисление `WoSClassRow()`, `roughness`, `alpha`, `albedo`, `coverage`, `metal`, `f0`, `f90`, `fv` из цикла по источникам света (`WoSPbrPrepareMaterial(...)` 1 раз на пиксель перед солнцем и 8 лампами).
3. **Temporal PCSS:**
   - В `deferred_sun_visibility.hlsl` вращать `BlockerDisk` и `FilterDisk` по кадрам (`ambientFrameNumber % 64`, как в `ContactTune.w`) при активном TAA/DLAA.
   - Добавить режим/настройку снижения числа тапов с `12 + 16` до `8 + 12` (экономия ~30% времени PCSS при сохранении мягкости за счёт TAA/DLAA).

### Критерии приёмки
- `gpu_profiler` (`sun_visibility` + `resolve`) быстрее прежнего монолитного `resolve` на 20–35%.
- Побайтное или визуальное совпадение освещения в `view 0` и `view 1`.

---

## Фаза 2 — Linear-Z Mipchain + Bent Normals + Specular Occlusion (GTAO ×2–3 быстрее и чище)

**Проблема:** `deferred_ambient_occlusion.hlsl` делает `3 × 12 × 2 = 72` выборки полноразмерного `SceneDepth` с шагом до всего экрана (промахи L1/L2 кэша) + `64` выборки height map, и на каждом из 72 тапов выполняет `4×4` матричный `Position()`. При этом уже вычисленные углы горизонтов `hPositive`/`hNegative` используются только для скалярного AO.

### Задачи
1. **Проход Linear View-Z + 4-уровневый Mipchain (`R32F` или `R16F`):**
   - Построить пирамиду линейной глубины `1/2 → 1/4 → 1/8 → 1/16`.
   - В `deferred_ambient_occlusion.hlsl` выбирать уровень мипа по длине шага `offset` (устраняет cache thrashing) и восстанавливать позицию в view-space за 2 умножения вместо `4×4 InverseVP`.
2. **Bent Normals (Jimenez et al. 2016):**
   - По уже вычисленным `hPositive`/`hNegative` в каждом слайсе интегрировать среднее открытое направление (Bent Normal, ~6 инструкций).
   - Перевести `ambientTexture` и `ambientHistory[2]` с `R32F`/`G32R32F` на `A16B16G16R16F` (хранить `ao` + octahedral `bentNormal.xy` + `depth/confidence`).
3. **Направленный Sky IBL + Specular Occlusion в `sky_resolve.hlsl`:**
   - Подавать Bent Normal в диффузный Sky IBL (в переулках и под козырьками цвет неба берётся из открытой стороны неба).
   - Добавить формулу **Lagarde Specular Occlusion**:
     ```hlsl
     float specAO = saturate(pow(saturate(dot(n, view)) + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao);
     ```
     Убирает «светящиеся» отражения неба в тёмных углах, складках и под мостами.

---

## Фаза 3 — Визуальный апгрейд («уровень ремастера»)

### Задачи
1. **AgX Filmic Tonemapping + опциональный Dual-Kawase Bloom:**
   - Добавить опциональный пост-проход поверх линейного HDR (перед нативным тонмаппером / HUD) с **AgX** (или ACES) и настройкой экспозиции/насыщенности в `settings.ini` и ImGui-меню.
   - Убирает жёсткий клиппинг 2008 года в плоский жёлтый/белый на ярком небе, неоне и эффектах симбиота.
2. **Геройский шейдинг костюмов Человека-паука:**
   - **Cloth Sheen** (Charlie/Ashikhmin) для красного/синего костюма (класс `body` / `rainClass == 2` при `rain == 0`) — мягкий бархатистый край ткани на скользящих углах.
   - **Clearcoat-лоб** для чёрного костюма симбиота и симбиотной массы (класс `13`, `WoSSymbioteClass`) — живой влажный глянец поверх тёмной базы (математика аналогична `RainCoat`).
3. **Темпоральная репроекция для волюметрических лучей (`deferred_volumetric.hlsl`):**
   - Добавить темпоральный проход (аналогично `deferred_ambient_temporal.hlsl`) для half-res буфера волюметрики.
   - Позволит снизить `[Volumetric] Steps` с `24–32` до `12–16` при заметно более гладких и чистых лучах.
4. **Мип-цепочка `SceneHDR` для `water_ssr.hlsl`:**
   - Генерировать 4 уровня мипов копии `SceneHDR` (через `StretchRect` с `D3DTEXF_LINEAR`) и сэмплить мип в `water_ssr.hlsl` по функции от `hitT * Look.w` — даёт физически правдоподобное размытие дальних отражений на ряби.

---

## Фаза 4 — Архитектурный прорыв: `WoS_DLSS_Host.exe` → `WoS_Vulkan_Host.exe` (x64 Vulkan 1.3 Compute Sidecar)

**Идея:** В проекте уже работает x64 Vulkan 1.3 процесс (`WoS_DLSS_Host.exe`), обменивающийся GPU-текстурами с DXVK через `ID3D9VkInteropDevice` и timeline semaphore без ожидания на CPU игры. Сейчас он используется только для DLAA, хотя снимает **все** ограничения 32-битного D3D9 SM3.0 (32 регистра, отсутствие Compute Shaders, отсутствие LDS/subgroups, лимит 4 ГБ x86 VA).

### Задачи
1. **DLSS Super Resolution (Quality / Balanced / Performance) в `WoS_DLSS_Host.exe`:**
   - Расширить IPC (`WoS_DLSS/shared/wos_dlss_ipc.h`), передавая `renderWidth/renderHeight` отдельно от `outputWidth/outputHeight` и режим `NVSDK_NGX_PerfQuality_Value`.
   - Это самый большой единичный прирост FPS на GPU (с 52 FPS → 80–90+ FPS).
2. **Расширить набор расшаренных текстур через `ID3D9VkInteropTexture`:**
   - Передать в хост `SceneDepth`, `G-buffer RT1..3` и `CascadeAtlas` в рамках той же GPU-синхронизации.
3. **Вынести самые тяжёлые проходы в Vulkan Compute Shaders:**
   - **Froxel Volumetric Fog + Sun/Lamp Shafts** (3D-сетка `160×90×64` с темпоральной репроекцией и интегрированием в compute — ~0.3–0.5 мс).
   - **Compute Hi-Z Depth Pyramid + GTAO + SVGF/ReBLUR денойзер** с shared memory (LDS).
   - **2.5D Irradiance Grid вокруг камеры** на основе существующей top-down height map (обновление 1/4 сетки за кадр) — стабильный цветной 2-й отскок GI от освещённых фасадов, не пропадающий при повороте камеры.

---

## Фаза 5 — Инженерная гигиена и портативность

1. **Убрать абсолютные пути `B:/Games/Spider Man - Web of Shadows/...` (сейчас 122 вхождения):**
   - Перейти на относительные `#include` и `-I` пути в `build_integration.ps1`.
   - Сделать поиск Visual Studio через `vswhere.exe` вместо захардкоженного пути к VS 2026 / MSVC `14.51.36231`.
2. **Разбить монолит `wos_clouds_menu.cpp` (3461 строка) на отдельные `.cpp`:**
   - Вынести UI (ImGui меню), хуки D3D9/DirectInput, `WosDeferred`, `WosTaa`, `WosDlss` в отдельные единицы трансляции для быстрой инкрементальной пересборки.
3. **Определиться с лицензией** для собственного кода мода (`LICENSE` в корне репозитория).
