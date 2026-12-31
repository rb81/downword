#pragma once

#include <QString>

// Shows the file or folder at `path` selected in the desktop's file manager,
// or opens the folder it is in when the desktop can't do that.
void showInFileManager(const QString &path);
