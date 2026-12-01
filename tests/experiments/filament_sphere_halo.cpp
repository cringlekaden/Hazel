#include <filament/Engine.h>
#include <filament/Camera.h>
#include <filament/Renderer.h>
#include <filament/RenderTarget.h>
#include <filament/Scene.h>
#include <filament/Texture.h>
#include <filament/View.h>
#include <filament/Viewport.h>
#include <filament/IndirectLight.h>
#include <gltfio/AssetLoader.h>
#include <gltfio/FilamentAsset.h>
#include <gltfio/ResourceLoader.h>
#include <gltfio/MaterialProvider.h>
#include <gltfio/materials/uberarchive.h>
#include <ktxreader/Ktx1Reader.h>
#include <utils/EntityManager.h>
#include <utils/Panic.h>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>
#include <iostream>

using namespace filament;
static std::vector<uint8_t> Bytes(const char* path)
{
    std::ifstream input(path,std::ios::binary);
    std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    if (bytes.empty()) throw std::runtime_error(path);
    return bytes;
}
int main(int argc, char **argv) try
{
    if (argc != 5) return 2;
    auto* engine = Engine::create(Engine::Backend::METAL);
    auto* scene = engine->createScene();
    auto* renderer = engine->createRenderer();
    auto* view = engine->createView();
    auto* materials = gltfio::createUbershaderProvider(engine,UBERARCHIVE_DEFAULT_DATA,UBERARCHIVE_DEFAULT_SIZE);
    auto* loader = gltfio::AssetLoader::create({engine,materials});
    const auto glb = Bytes(argv[1]);
    auto* asset = loader->createAsset(glb.data(), uint32_t(glb.size()));
    if (!asset) throw std::runtime_error("Could not load glTF fixture");
    gltfio::ResourceConfiguration config{};
    config.engine=engine;
    gltfio::ResourceLoader resourceLoader(config);
    if (!resourceLoader.loadResources(asset))
        throw std::runtime_error("Could not load glTF geometry");
    scene->addEntities(asset->getEntities(),asset->getEntityCount());

    auto bytes = Bytes(argv[2]);
    auto* ktx = new image::Ktx1Bundle(bytes.data(),uint32_t(bytes.size()));
    math::float3 sh[9];
    if (!ktx->getSphericalHarmonics(sh))
        throw std::runtime_error("Missing cmgen irradiance coefficients");
    auto* cube = ktxreader::Ktx1Reader::createTexture(engine,ktx,false);
    auto* ibl = IndirectLight::Builder().reflections(cube).irradiance(3,sh)
        .intensity(std::stof(argv[3])).build(*engine);
    scene->setIndirectLight(ibl);

    auto cameraEntity = utils::EntityManager::get().create();
    auto* camera = engine->createCamera(cameraEntity);
    camera->lookAt({0,0,5},{0,0,0},{0,1,0});
    camera->setProjection(Camera::Projection::ORTHO,-2.4,2.4,-1.35,1.35,.1,20);
    camera->setExposure(1.f);
    constexpr unsigned width=768, height=432;
    auto* swap=engine->createSwapChain(width,height);
    auto* color=Texture::Builder().width(width).height(height).levels(1)
        .format(Texture::InternalFormat::RGBA16F)
        .usage(Texture::Usage::COLOR_ATTACHMENT|Texture::Usage::BLIT_SRC|Texture::Usage::SAMPLEABLE).build(*engine);
    auto* depth=Texture::Builder().width(width).height(height).levels(1)
        .format(Texture::InternalFormat::DEPTH32F).usage(Texture::Usage::DEPTH_ATTACHMENT).build(*engine);
    auto* target=RenderTarget::Builder().texture(RenderTarget::AttachmentPoint::COLOR,color)
        .texture(RenderTarget::AttachmentPoint::DEPTH,depth).build(*engine);
    view->setCamera(camera);
    view->setScene(scene);
    view->setViewport({0,0,width,height});
    view->setRenderTarget(target);
    view->setPostProcessingEnabled(false);
    view->setAntiAliasing(AntiAliasing::NONE);
    view->setDithering(Dithering::NONE);
    Renderer::ClearOptions clear;
    clear.clear = true;
    clear.clearColor = {0,0,0,1};
    renderer->setClearOptions(clear);
    std::vector<uint16_t> output(width*height*4);
    bool copied = false;
    for (int i=0;i<5;++i) {
        if (renderer->beginFrame(swap)) {
            renderer->render(view);
            renderer->readPixels(target,0,0,width,height,backend::PixelBufferDescriptor(
                output.data(),output.size()*sizeof(uint16_t),backend::PixelDataFormat::RGBA,
                backend::PixelDataType::HALF,[](void*,size_t,void* finished){*static_cast<bool*>(finished)=true;}, &copied));
            renderer->endFrame();
        }
        engine->flushAndWait();
    }
    if (!copied)
        throw std::runtime_error("Filament did not complete readback");
    std::ofstream result(argv[4],std::ios::binary);
    result.write(reinterpret_cast<const char*>(output.data()),output.size()*sizeof(uint16_t));
    result.close();
    view->setScene(nullptr);
    view->setCamera(nullptr);
    scene->setIndirectLight(nullptr);
    loader->destroyAsset(asset);
    gltfio::AssetLoader::destroy(&loader);
    materials->destroyMaterials();
    delete materials;
    engine->destroyCameraComponent(cameraEntity);
    utils::EntityManager::get().destroy(cameraEntity);
    engine->destroy(view);
    engine->destroy(target);
    engine->destroy(color);
    engine->destroy(depth);
    engine->destroy(ibl);
    engine->destroy(cube);
    engine->destroy(scene);
    engine->destroy(swap);
    engine->destroy(renderer);
    Engine::destroy(&engine);
    std::cout<<"PASS Filament linear FP16 spheres, 768 x 432\n";
} catch (const utils::Panic& error) {
    std::cerr << error.what() << '\n';
    return 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
