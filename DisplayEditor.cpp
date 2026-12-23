/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "DisplayEditor.h"

#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QImageReader>
#include <QPainter>
#include <QVBoxLayout>

static const int WIDTH  = 96;
static const int HEIGHT = 39;

static MojoImage Pack(const QImage& image)
{
    MojoImage bytes = {};
    for(int y = 0; y < HEIGHT; y++)
        for(int x = 0; x < WIDTH; x++)
            if(qGray(image.pixel(x, y)) > 127) bytes[x + (y / 8) * WIDTH] |= 1 << (y % 8);
    return bytes;
}

static QImage EmptyCanvas()
{
    QImage image(WIDTH, HEIGHT, QImage::Format_RGB32);
    image.fill(Qt::black);
    return image;
}

DisplayEditor::DisplayEditor(SendCallback send, QWidget* parent)
    : QGroupBox("Side display", parent), send(send), canvas(EmptyCanvas())
{
    mode = new QComboBox();
    mode->addItem("Text",               TEXT);
    mode->addItem("Picture",            PICTURE);
    mode->addItem("MOJO logo",          MOJO_DISPLAY_LOGO);
    mode->addItem("DPI value",          MOJO_DISPLAY_DPI);
    mode->addItem("Sensor information", MOJO_DISPLAY_SENSOR);
    mode->addItem("Polling rate",       MOJO_DISPLAY_POLLING);
    mode->addItem("Firmware version",   MOJO_DISPLAY_FIRMWARE);
    mode->addItem("Blank",              BLANK);

    text = new QPlainTextEdit();
    text->setPlaceholderText("Short text, one or two lines");
    text->setFixedSize(WIDTH * 3, 60);
    choose  = new QPushButton("Choose picture...");
    invert  = new QCheckBox("Invert");
    preview = new QLabel();
    preview->setFixedSize(WIDTH * 3, HEIGHT * 3);
    hint    = new QLabel();
    hint->setWordWrap(true);
    submit  = new QPushButton("Send to display");

    QHBoxLayout* row = new QHBoxLayout();
    row->addWidget(mode);
    row->addWidget(choose);
    row->addWidget(invert);
    row->addWidget(submit);
    row->addStretch();

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addLayout(row);
    layout->addWidget(text);
    layout->addWidget(preview);
    layout->addWidget(hint);

    connect(mode,   &QComboBox::currentIndexChanged, this, [this] { Update(); });
    connect(text,   &QPlainTextEdit::textChanged,    this, [this] { Update(); });
    connect(invert, &QCheckBox::toggled,             this, [this] { Update(); });
    connect(choose, &QPushButton::clicked,           this, [this] { ChoosePicture(); });
    connect(submit, &QPushButton::clicked,           this, [this]
    {
        const int selected = mode->currentData().toInt();
        this->send(selected >= TEXT ? MOJO_DISPLAY_CUSTOM : selected, Pack(canvas));
    });
    Update();
}

void DisplayEditor::ChoosePicture()
{
    const QString file = QFileDialog::getOpenFileName(this, "Choose picture", QString(),
                                                      "Pictures (*.png *.jpg *.jpeg *.bmp *.gif)");
    if(file.isEmpty()) return;
    QImageReader reader(file);
    reader.setAutoTransform(true);
    picture = reader.read();
    Update();
    if(picture.isNull()) hint->setText("Could not read this picture.");
}

QImage DisplayEditor::RenderText(bool& fits) const
{
    QImage        image = EmptyCanvas();
    const QString value = text->toPlainText().trimmed();
    const QRect   area(1, 0, WIDTH - 2, HEIGHT);
    const int     flags = Qt::AlignCenter | Qt::TextWordWrap;

    fits = value.isEmpty();
    if(fits) return image;

    QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    font.setStyleStrategy(QFont::NoAntialias);
    font.setBold(true);

    QPainter painter(&image);
    painter.setPen(Qt::white);
    for(int size = 30; size >= 8 && !fits; size--)
    {
        font.setPixelSize(size);
        painter.setFont(font);
        const QRect used = painter.boundingRect(QRect(1, 0, WIDTH - 2, 1000), Qt::AlignHCenter | Qt::TextWordWrap, value);
        fits = used.width() <= area.width() && used.height() <= HEIGHT;
    }
    painter.drawText(area, flags, value);
    return image;
}

QImage DisplayEditor::RenderPicture() const
{
    QImage image = EmptyCanvas();
    if(picture.isNull()) return image;

    const QImage scaled = picture.scaled(WIDTH, HEIGHT, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter     painter(&image);
    painter.drawImage((WIDTH - scaled.width()) / 2, (HEIGHT - scaled.height()) / 2, scaled);
    painter.end();
    return image.convertToFormat(QImage::Format_Mono, Qt::DiffuseDither).convertToFormat(QImage::Format_RGB32);
}

void DisplayEditor::Update()
{
    const int  selected = mode->currentData().toInt();
    const bool custom   = selected == TEXT || selected == PICTURE;
    bool       ready    = true;

    canvas = EmptyCanvas();
    hint->clear();
    if(selected == TEXT)
    {
        canvas = RenderText(ready);
        if(!ready) hint->setText("This text is too long for the display.");
        ready = ready && !text->toPlainText().trimmed().isEmpty();
    }
    if(selected == PICTURE)
    {
        canvas = RenderPicture();
        ready  = !picture.isNull();
    }
    if(custom && invert->isChecked()) canvas.invertPixels();

    text->setVisible(selected == TEXT);
    choose->setVisible(selected == PICTURE);
    invert->setVisible(custom);
    preview->setVisible(custom);
    preview->setPixmap(QPixmap::fromImage(canvas.scaled(preview->size())));
    submit->setEnabled(ready);
}
