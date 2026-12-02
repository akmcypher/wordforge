#pragma once
#include "core/document/document.hpp"
#include <optional>
#include <string>
class QWidget;
class QString;
namespace wf {
class PageView;
void insertPictureDialog(PageView *, QWidget *);
void pictureSizeDialog(PageView *, QWidget *);
void replacePictureDialog(PageView *, QWidget *);
void compressPictureDialog(PageView *, QWidget *);
ImageResource loadPicture(const QString &path);
std::optional<ImageResource> downsamplePicture(const ImageResource &, int width, int height);
// Decodes picture bytes in any format Qt reads (JPEG, GIF, BMP...) within the preview
// limits and re-encodes them as PNG; nothing when that fails. Used for DOCX import.
std::optional<std::string> pictureToPng(const std::string &bytes);
} // namespace wf
