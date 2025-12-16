Тема: написание программы с использованием API Vulkan.

Vulkan - это API для программирования GPU. В качестве демонстрационной задачи,
которую нужно выполнить, используя Vulkan, был выбран Ray marching
(https://en.wikipedia.org/wiki/Ray_marching).

Как собирать:
1. скачать репозиторий с github
2. сконфигурировать проект в CMake (нужно будет выбрать версию сборки и папку для установки);
   Для своей сборки проект требует наличия на компьютере самого Vulkan (строка find_package(Vulkan) в CMake),
   а также устройства, поддерживающего это API;
   Vulkan SDK можно скачать по этой ссылке: https://vulkan.lunarg.com/sdk/home
3. собрать CMake проект
4. установить его

Как запускать:
1. перейти в папку bin в директории установки
2. запустить программу vkmarcher

Сама программа vkraymarcher рендерит заранее заданную в ней 3D сцену в файл marcher_result.png,
выполняя алгоритм Raymarching-а с помощью compute-шейдера. Параметры рендер-камеры настраиваются
в файле camera.txt. В первой строке задаётся её позиция (необходимо, к сожалению, чтобы камера находилась в 
пределах bounding box-а сцены), во второй - направление взгляда, в третьей - FOV (в градусах).

В качестве внешних зависимостей (помимо Vulkan-а) используются header-only библиотеки Vulkan Memory Allocator
(https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) и stb-image (https://github.com/nothings/stb).
Они уже включены в репозиторий и скачивать их отдельно не нужно.

Сам исходный код программы находится в 4 файлах:
1. src/cg.h - в этом файле реализован вектор длины 3
2. src/shaders/march.comp - в этом файле реализован compute-шейдер, выполняющий raymarching
3. src/shaders/marchShaderIR.h - в этом файле находится промежуточное представление шейдера march.comp
4. src/main.cpp - в этом файле находится сама программа.

Основные функции из main.cpp:
* ReadCameraConfig - считывает параметры камеры из файла camera.txt
* InitializeVulkan - выполняет инициализацию контекста Vulkan и Vulkan Memory Allocator
* CreateWorld - создаёт 3D сцену для рендера
* ProduceImage - выполняет рендеринг сцены и пишет итоговое изображение в файл
* FinalizeVulkan - завершает контексты Vulkan и Vulkan Memory Allocator
