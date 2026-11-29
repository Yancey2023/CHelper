/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "CHelperQt.h"
#include "ui_chelper.h"
#include <QAbstractListModel>
#include <QCache>
#include <QClipboard>
#include <QFile>
#include <QListView>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QSet>
#include <QStyle>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fmt/xchar.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    // 通过字符串视图同时接收普通字符串和pmr字符串，避免额外复制
    QString toQString(std::u16string_view string) {
        return QString::fromUtf16(string.data(), static_cast<qsizetype>(string.size()));
    }

    constexpr int wikiIconRole = Qt::UserRole;
    constexpr int iconSize = 18;

    class SuggestionModel final : public QAbstractListModel {
    private:
        // 补全项可能引用命令上下文中的内存，先销毁补全项再释放上下文。
        std::shared_ptr<const CHelper::CommandContext> context;
        std::vector<CHelper::AutoSuggestion::Suggestion> suggestions;

    public:
        using QAbstractListModel::QAbstractListModel;

        int rowCount(const QModelIndex &parent = {}) const override {
            return parent.isValid() ? 0 : static_cast<int>(suggestions.size());
        }

        QVariant data(const QModelIndex &index, int role) const override {
            if (!index.isValid() || index.row() >= rowCount()) return {};

            const auto &content = *suggestions[static_cast<size_t>(index.row())].content;
            if (role == wikiIconRole) {
                const auto *preview = content.preview;
                return preview != nullptr && preview->kind == CHelper::SuggestionPreviewKind::ICON
                               ? toQString(preview->value)
                               : QString{};
            }
            if (role == Qt::DisplayRole || role == Qt::EditRole) {
                QString label = toQString(content.name);
                if (content.description.has_value()) {
                    label.append(QStringLiteral(" - ")).append(toQString(*content.description));
                }
                return label;
            }
            return {};
        }

        void setSuggestions(const std::shared_ptr<const CHelper::CommandContext> &source, size_t cursor) {
            auto next = source->getSuggestions(cursor);
            beginResetModel();
            suggestions = std::move(next);
            context = source;
            endResetModel();
        }
    };

    class SuggestionIconDelegate final : public QStyledItemDelegate {
    private:
        QListView *view;
        QNetworkAccessManager *network;
        mutable QSet<QString> pending;
        mutable QCache<QString, QPixmap> icons{256};

        void requestIcon(const QString &url) const {
            if (pending.size() >= 8 || pending.contains(url)) return;
            static const QRegularExpression wikiIconUrl(
                    QStringLiteral(R"(^https://zh\.minecraft\.wiki/images/[A-Za-z0-9_%.()'!+,~\-]+\.(png|gif|webp)$)"));
            if (!wikiIconUrl.match(url).hasMatch()) return;

            pending.insert(url);
            QNetworkRequest request{QUrl(url)};
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
            request.setTransferTimeout(10000);
            auto *reply = network->get(request);
            connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
                QPixmap pixmap;
                if (reply->error() == QNetworkReply::NoError) {
                    pixmap.loadFromData(reply->readAll());
                }
                if (!pixmap.isNull()) {
                    const int pixels = qRound(iconSize * view->devicePixelRatioF());
                    pixmap = pixmap.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::FastTransformation);
                }
                icons.insert(url, new QPixmap(pixmap));
                pending.remove(url);
                reply->deleteLater();
                view->viewport()->update();
            });
        }

    public:
        explicit SuggestionIconDelegate(QListView *view)
            : QStyledItemDelegate(view), view(view), network(new QNetworkAccessManager(this)) {}

        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            auto size = QStyledItemDelegate::sizeHint(option, index);
            size.setHeight(std::max(size.height(), iconSize + 2));
            return size;
        }

        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            const auto url = index.data(wikiIconRole).toString();
            if (url.isEmpty()) {
                QStyledItemDelegate::paint(painter, option, index);
                return;
            }
            QStyleOptionViewItem row(option);
            initStyleOption(&row, index);
            row.features |= QStyleOptionViewItem::HasDecoration;
            row.decorationSize = QSize(iconSize, iconSize);
            const auto *icon = icons.object(url);
            if (icon == nullptr) {
                requestIcon(url);
            }
            const auto *style = view->style();
            style->drawControl(QStyle::CE_ItemViewItem, &row, painter, view);
            if (icon != nullptr && !icon->isNull()) {
                const auto decoration = style->subElementRect(QStyle::SE_ItemViewItemDecoration, &row, view);
                const auto size = icon->size().scaled(decoration.size(), Qt::KeepAspectRatio);
                const auto target = QStyle::alignedRect(row.direction, row.decorationAlignment, size, decoration);
                painter->save();
                painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
                painter->drawPixmap(target, *icon);
                painter->restore();
            }
        }
    };
}// namespace

CHelperApp::CHelperApp(QWidget *parent)
    : QMainWindow(parent),
      ui(new Ui::CHelperApp) {
    ui->setupUi(this);
    setWindowIcon(QIcon(":/img/logo.webp"));
#if CHelperDebug
    std::filesystem::path resourcePath(RESOURCE_DIR);
    core = CHelper::CHelperCore::createByDirectory(resourcePath / "resources" / "beta" / "vanilla");
#else
    QFile file(":/assets/release-experiment.cpack");
    if (file.open(QIODevice::ReadOnly) && file.isReadable()) {
        const QByteArray cpackData = file.readAll();
        core = CHelper::CHelperCore::createByBinary(std::string_view(cpackData.data(), cpackData.size()));
    }
#endif
    if (core == nullptr) [[unlikely]] {
        throw std::runtime_error("fail to load cpack");
    }
    ui->listView->setModel(new SuggestionModel(this));
    ui->listView->setItemDelegate(new SuggestionIconDelegate(ui->listView));
    ui->listView->setUniformItemSizes(true);
    ui->listView->setMovement(QListView::Static);
    ui->listView->setEditTriggers(QListView::NoEditTriggers);
    ui->listView->setVerticalScrollMode(QListView::ScrollPerPixel);
    ui->listView->setSpacing(2);
    onSelectionChanged();
    ui->lineEdit->setFocus();
    connect(ui->listView, &QListView::clicked, this, &CHelperApp::onSuggestionClick);
    connect(ui->lineEdit, &QLineEdit::textChanged, this, &CHelperApp::onSelectionChanged);
    connect(ui->lineEdit, &QLineEdit::cursorPositionChanged, this, &CHelperApp::onSelectionChanged);
    connect(ui->copyButton, &QPushButton::clicked, this, &CHelperApp::copy);
}

CHelperApp::~CHelperApp() {
    delete ui;
    delete core;
}

void CHelperApp::onSelectionChanged() {
    if (core == nullptr) [[unlikely]] {
        return;
    }
    const QString text = ui->lineEdit->text();
    const int cursorPosition = ui->lineEdit->cursorPosition();
    const bool textChanged = context == nullptr || text != lastText;
    // 一次输入可以同时发出文本和光标信号。有相同的输入状态时保留当前列表。
    if (!textChanged && cursorPosition == lastCursorPosition) {
        return;
    }
    lastCursorPosition = cursorPosition;
    if (textChanged) {
        context.reset(core->createContext(text.toStdU16String()), &CHelper::CHelperCore::deleteContext);
        lastText = text;
        if (text.isEmpty()) {
            ui->structureLabel->setText("欢迎使用CHelper");
            ui->errorReasonLabel->clear();
        } else {
            ui->structureLabel->setText(QString::fromStdU16String(context->getStructure()));
            const auto errorReasons = context->getErrorReasons();
            if (errorReasons.empty()) [[unlikely]] {
                ui->errorReasonLabel->clear();
            } else if (errorReasons.size() == 1) [[unlikely]] {
                ui->errorReasonLabel->setText(toQString(errorReasons[0]->getMessage()));
            } else {
                std::u16string result = u"可能的错误原因：";
                for (size_t i = 0; i < errorReasons.size(); ++i) {
                    result.append(fmt::format(u"\n{}. {}", i, errorReasons[i]->getMessage()));
                }
                ui->errorReasonLabel->setText(QString::fromStdU16String(result));
            }
        }
    }
    const size_t cursor = static_cast<size_t>(cursorPosition);
    ui->descriptionLabel->setText(text.isEmpty() ? QStringLiteral("作者：Yancey") : QString::fromStdU16String(context->getParamHint(cursor)));
    static_cast<SuggestionModel *>(ui->listView->model())->setSuggestions(context, cursor);
    ui->listView->scrollToTop();
}

void CHelperApp::onSuggestionClick(const QModelIndex &index) {
    if (context == nullptr) [[unlikely]] {
        return;
    }
    std::optional<std::pair<std::u16string, size_t>> result = context->applySuggestion(
            static_cast<size_t>(ui->lineEdit->cursorPosition()), static_cast<size_t>(index.row()));
    if (result.has_value()) [[likely]] {
        ui->lineEdit->setText(QString::fromStdU16String(result.value().first));
        ui->lineEdit->setCursorPosition(static_cast<int>(result.value().second));
        ui->lineEdit->setFocus();
    } else {
        qDebug() << "suggestion index is out of range: " << index.row();
    }
}

void CHelperApp::copy() const {
    QClipboard *clip = QApplication::clipboard();
    clip->setText(ui->lineEdit->text());
}

int main(int argc, char *argv[]) {
    QApplication application(argc, argv);
    CHelperApp app;
    app.show();
    return QApplication::exec();
}
