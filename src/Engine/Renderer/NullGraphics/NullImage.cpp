
#include "NullImage.h"

// image that does CPU-side pixel loading but never uploads to GPU
NullImage::NullImage(std::string filepath, bool mipmapped) : Image(std::move(filepath), mipmapped) {}
NullImage::NullImage(i32 width, i32 height, bool mipmapped) : Image(width, height, mipmapped) {}

void NullImage::bind(unsigned int /*textureUnit*/) const {}
void NullImage::unbind() const {}

void NullImage::updateRegions(Mc::span<const McIRect> /*rects*/, const u8* /*rgbaPixels*/) {}
bool NullImage::resize(i32 w, i32 h) {
    this->iWidth = w;
    this->iHeight = h;
    return true;
}

void NullImage::init() {
    if(!this->isAsyncReady()) return;
    this->rawImage.clear();
    this->setReady(true);
}
void NullImage::initAsync() {
    if(!this->bCreatedImage)
        this->setAsyncReady(loadRawImage());
    else
        this->setAsyncReady(true);
}
void NullImage::destroy() { this->rawImage.clear(); }
