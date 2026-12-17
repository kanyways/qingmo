#ifndef XML_LOADER_H_INCLUDED
#define XML_LOADER_H_INCLUDED

#include <string>
#include <tinyxml2.h>

#if defined(BUILD_QT)
#include <QByteArray>
#include <QFile>
#include <QString>
#endif

namespace tex {

/**
 * 加载 XML 资源文件。
 * QingMo 补丁：支持 Qt 资源路径（以 ':' 开头，如 ":/res/greek/language_greek.xml"），
 * 其余路径仍走 tinyxml2 原生文件加载，保证离线单文件分发无需额外部署 res 目录。
 */
inline int loadXmlDocument(tinyxml2::XMLDocument& doc, const std::string& file) {
  if (!file.empty() && file[0] == ':') {
#if defined(BUILD_QT)
    QFile f(QString::fromStdString(file));
    if (!f.open(QIODevice::ReadOnly)) return tinyxml2::XML_ERROR_FILE_NOT_FOUND;
    const QByteArray data = f.readAll();
    return doc.Parse(data.constData(), static_cast<size_t>(data.size()));
#else
    return tinyxml2::XML_ERROR_FILE_NOT_FOUND;
#endif
  }
  return doc.LoadFile(file.c_str());
}

}  // namespace tex

#endif  // XML_LOADER_H_INCLUDED
