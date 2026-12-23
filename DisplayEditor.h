/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <functional>

#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QImage>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>

#include "MojoDevice.h"

/* Settings for the monochrome side display (96 x 39 pixels). */
class DisplayEditor : public QGroupBox
{
    Q_OBJECT

public:
    /* The image is only used with MOJO_DISPLAY_CUSTOM. */
    typedef std::function<void(int mode, const MojoImage& image)> SendCallback;

    explicit DisplayEditor(SendCallback send, QWidget* parent = nullptr);

private:
    enum { TEXT = 100, PICTURE, BLANK };

    void   ChoosePicture();
    void   Update();
    QImage RenderText(bool& fits) const;
    QImage RenderPicture() const;

    SendCallback    send;
    QImage          canvas;
    QImage          picture;
    QComboBox*      mode;
    QPlainTextEdit* text;
    QPushButton*    choose;
    QCheckBox*      invert;
    QLabel*         preview;
    QLabel*         hint;
    QPushButton*    submit;
};
