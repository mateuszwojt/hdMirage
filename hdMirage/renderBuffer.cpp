#include "renderBuffer.h"

PXR_NAMESPACE_OPEN_SCOPE

HdMirageRenderBuffer::HdMirageRenderBuffer(const SdfPath& bprimId)
  : HdRenderBuffer(bprimId)
  , _width(0)
  , _height(0)
{
}

bool
HdMirageRenderBuffer::Allocate(const GfVec3i& dimensions,
                            HdFormat format,
                            bool multiSampled)
{
    _Deallocate();

    // 2D buffer for now!
    TF_VERIFY(dimensions[2] == 1);

    _width = dimensions[0];
    _height = dimensions[1];
    _format = format;
    _buffer.resize(_width * _height * HdDataSizeOfFormat(format));

    return true;
}

unsigned int
HdMirageRenderBuffer::GetWidth() const
{
    return _width;
}

unsigned int
HdMirageRenderBuffer::GetHeight() const
{
    return _height;
}

unsigned int
HdMirageRenderBuffer::GetDepth() const
{
    return 1;
}

HdFormat
HdMirageRenderBuffer::GetFormat() const
{
    return _format;
}

bool
HdMirageRenderBuffer::IsMultiSampled() const
{
    return false;
}

void*
HdMirageRenderBuffer::Map()
{
    _mappers.fetch_add(1);
    return static_cast<void*>(_buffer.data());
}

void
HdMirageRenderBuffer::Unmap()
{
    _mappers.fetch_sub(1);
}

bool
HdMirageRenderBuffer::IsMapped() const
{
    return _mappers.load() > 0;
}

bool
HdMirageRenderBuffer::IsConverged() const
{
    return _converged.load();
}

void
HdMirageRenderBuffer::SetConverged(bool converged)
{
    _converged.store(converged);
}

void
HdMirageRenderBuffer::Resolve()
{
    // Nothing to do, there is only a single internal buffer for read/write.
    return;
}

void
HdMirageRenderBuffer::_Deallocate()
{
    TF_VERIFY(!IsMapped());
    
    if (_width != 0 && _height != 0) {
        _buffer.clear();
        _buffer.shrink_to_fit();
        _width = 0;
        _height = 0;
        _format = HdFormatInvalid;
        _converged.store(false);
    }
}

PXR_NAMESPACE_CLOSE_SCOPE