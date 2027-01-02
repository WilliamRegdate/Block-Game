#include "RenderTypes.h"

// ============================================================
// GPUBuffer
// ============================================================

GPUBuffer::GPUBuffer(GLsizeiptr capacityBytes, GLenum target, GLenum usage)
    : m_target(target), m_usage(usage)
{
    // GL_COPY_WRITE_BUFFER rather than m_target: a neutral binding point
    // reserved for generic data transfer, with no side effects on any other
    // binding state. Binding via m_target directly would be fine for most
    // targets, but GL_ELEMENT_ARRAY_BUFFER specifically IS part of VAO
    // state - rebinding an EBO there while some VAO happens to be bound
    // would silently reassociate that VAO's element buffer. Bind()/Unbind()
    // below still use the real target for actual rendering use; only this
    // constructor and Upload() (pure data transfer) use the neutral one.
    glGenBuffers(1, &ID);
    glBindBuffer(GL_COPY_WRITE_BUFFER, ID);
    glBufferData(GL_COPY_WRITE_BUFFER, capacityBytes, nullptr, usage);
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
}

void GPUBuffer::Upload(GLintptr offsetBytes, const void* data, GLsizeiptr sizeBytes)
{
    glBindBuffer(GL_COPY_WRITE_BUFFER, ID);
    glBufferSubData(GL_COPY_WRITE_BUFFER, offsetBytes, sizeBytes, data);
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
}

void GPUBuffer::Reallocate(GLsizeiptr capacityBytes)
{
    glBindBuffer(GL_COPY_WRITE_BUFFER, ID);
    glBufferData(GL_COPY_WRITE_BUFFER, capacityBytes, nullptr, m_usage);
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
}

bool GPUBuffer::Grow(GLsizeiptr oldBytes, GLsizeiptr newBytes)
{
    while (glGetError() != GL_NO_ERROR) {} // so the check below is about this allocation

    GLuint bigger = 0;
    glGenBuffers(1, &bigger);
    glBindBuffer(GL_COPY_WRITE_BUFFER, bigger);
    glBufferData(GL_COPY_WRITE_BUFFER, newBytes, nullptr, m_usage);

    const bool ok = glGetError() == GL_NO_ERROR;
    if (ok && oldBytes > 0)
    {
        glBindBuffer(GL_COPY_READ_BUFFER, ID);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, oldBytes);
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
    }
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

    if (!ok)
    {
        glDeleteBuffers(1, &bigger);
        return false;
    }
    glDeleteBuffers(1, &ID);
    ID = bigger;
    return true;
}

void GPUBuffer::Delete()
{
    glDeleteBuffers(1, &ID);
    ID = 0;
}


// ============================================================
// VBO
// ============================================================

void VBO::Bind()
{
    glBindBuffer(GL_ARRAY_BUFFER, ID);
}

void VBO::Unbind()
{
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}


// ============================================================
// EBO
// ============================================================

void EBO::Bind()
{
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ID);
}

void EBO::Unbind()
{
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}


// ============================================================
// SSBO
// ============================================================

void SSBO::BindBase(GLuint bindingIndex)
{
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, bindingIndex, ID);
}


// ============================================================
// IndirectBuffer
// ============================================================

void IndirectBuffer::Bind()
{
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, ID);
}

void IndirectBuffer::Unbind()
{
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
}


// ============================================================
// VAO
// ============================================================

VAO::VAO()
{
    glGenVertexArrays(1, &ID);
}

void VAO::LinkAttrib(GPUBuffer& buffer, GLuint layout, GLuint numComponents,
                      GLenum type, GLsizeiptr stride, void* offset,
                      GLuint divisor)
{
    // Self-contained rather than assuming the caller already bound
    // this VAO - a deliberate change from the original tutorial
    // pattern this was adapted from. Fine here since it's only
    // called a handful of times at setup, never per frame.
    Bind();
    glBindBuffer(GL_ARRAY_BUFFER, buffer.ID);

    // Integer types (the live-index lookup value, bone indices)
    // need the "I" variant - plain glVertexAttribPointer would
    // reinterpret/normalize the bits instead of passing them
    // through as true integers.
    const bool isIntegerType =
        (type == GL_INT || type == GL_UNSIGNED_INT ||
         type == GL_SHORT || type == GL_UNSIGNED_SHORT ||
         type == GL_BYTE || type == GL_UNSIGNED_BYTE);

    if (isIntegerType)
    {
        glVertexAttribIPointer(layout, numComponents, type, (GLsizei)stride, offset);
    }
    else
    {
        glVertexAttribPointer(layout, numComponents, type, GL_FALSE, (GLsizei)stride, offset);
    }

    glEnableVertexAttribArray(layout);

    if (divisor > 0)
    {
        glVertexAttribDivisor(layout, divisor);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    Unbind();
}

void VAO::Bind()
{
    glBindVertexArray(ID);
}

void VAO::Unbind()
{
    glBindVertexArray(0);
}

void VAO::Delete()
{
    glDeleteVertexArrays(1, &ID);
    ID = 0;
}


// ============================================================
// TextureArray
// ============================================================

TextureArray::TextureArray(GLsizei width, GLsizei height, GLsizei layerCount, GLsizei mipLevels,
                           GLenum internalFormat)
    : m_width(width), m_height(height)
{
    // Immutable storage (glTexStorage3D, GL 4.2+) needs the mip level count up front.
    glGenTextures(1, &ID);
    glBindTexture(GL_TEXTURE_2D_ARRAY, ID);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, mipLevels, internalFormat, width, height, layerCount);

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // Repeating is done in the shader (fract), since a texture is only part of a page.
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

void TextureArray::UploadLayer(GLint layer, const void* pixelData, GLenum format, GLenum type)
{
    glBindTexture(GL_TEXTURE_2D_ARRAY, ID);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, m_width, m_height, 1, format, type, pixelData);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

void TextureArray::GenerateMipmaps()
{
    glBindTexture(GL_TEXTURE_2D_ARRAY, ID);
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

void TextureArray::Bind(GLuint unit)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, ID);
}

void TextureArray::Delete()
{
    glDeleteTextures(1, &ID);
    ID = 0;
}