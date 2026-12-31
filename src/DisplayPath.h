#pragma once

#include <QString>

// How a place is named to the user. The sandbox reaches the files it was given
// through the document portal, whose paths mean nothing to them. These names
// are for showing only: files are still opened through their own path.
namespace paths {

// Whether this is a path the document portal made up.
bool isPortal(const QString &path);
// Where the file or folder really is, or an empty string if the system won't say.
QString shown(const QString &path);
// The same, with the home folder written as "~". Never the portal's own path.
QString location(const QString &path);
// Where the folder holding the file is.
QString folderLocation(const QString &file);
// The name of the folder that holds the file.
QString folderName(const QString &file);

} // namespace paths
