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
#include <QCache>
#include <QClipboard>
#include <QFile>
#include <QListView>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPixmap>
#include <QRegularExpression>
#include <QSet>
#include <QStringListModel>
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

    class SuggestionModel final : public QStringListModel {
    private:
        QStringList iconUrls;

    public:
        using QStringListModel::QStringListModel;

        QVariant data(const QModelIndex &index, int role) const override {
            if (role == wikiIconRole && index.isValid() && index.row() < iconUrls.size()) {
                return iconUrls.at(index.row());
            }
            return QStringListModel::data(index, role);
        }

        void setSuggestions(const std::vector<CHelper::AutoSuggestion::Suggestion> &suggestions) {
            QStringList labels;
            labels.reserve(static_cast<qsizetype>(suggestions.size()));
            iconUrls.clear();
            iconUrls.reserve(labels.capacity());
            for (const auto &suggestion: suggestions) {
                const auto &content = *suggestion.content;
                labels.append(toQString(content.name));
                if (content.description.has_value()) {
                    labels.last().append(QStringLiteral(" - ")).append(toQString(*content.description));
                }
                const auto *preview = content.preview;
                iconUrls.append(preview != nullptr && preview->kind == CHelper::SuggestionPreviewKind::ICON
                                        ? toQString(preview->value)
                                        : QString{});
            }
            setStringList(labels);
        }
    };

    class SuggestionIconDelegate final : public QStyledItemDelegate {
    private:
        QListView *view;
        QNetworkAccessManager *network;
        mutable QSet<QString> pending;
        mutable QCache<QString, QIcon> icons{256};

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
                    pixmap = pixmap.scaled(iconSize, iconSize, Qt::KeepAspectRatio);
                }
                icons.insert(url, new QIcon(pixmap));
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
            if (const auto *icon = icons.object(url)) {
                row.icon = *icon;
            } else {
                requestIcon(url);
            }
            view->style()->drawControl(QStyle::CE_ItemViewItem, &row, painter, view);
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
    onTextChanged(nullptr);
    ui->lineEdit->setFocus();
    connect(ui->listView, &QListView::clicked, this, &CHelperApp::onSuggestionClick);
    connect(ui->lineEdit, &QLineEdit::textChanged, this, [this] { onSelectionChanged(); });
    connect(ui->lineEdit, &QLineEdit::cursorPositionChanged, this, &CHelperApp::onSelectionChanged);
    connect(ui->copyButton, &QPushButton::clicked, this, &CHelperApp::copy);
}

CHelperApp::~CHelperApp() {
    delete ui;
    CHelper::CHelperCore::deleteContext(context);
    delete core;
}

void CHelperApp::onTextChanged([[maybe_unused]] const QString &string) {
    onSelectionChanged();
}

void CHelperApp::onSelectionChanged() {
    if (core == nullptr) [[unlikely]] {
        return;
    }
    QString string = ui->lineEdit->text();
    // lastText初值是null QString，与空文本比较相等，
    // 首次调用要靠context==nullptr触发创建，否则context保持nullptr导致解引用空指针
    if (context == nullptr || string != lastText) [[likely]] {
        // 文本内容改变时重新解析命令，生成新的命令上下文
        lastText = string;
        CHelper::CHelperCore::deleteContext(context);
        context = core->createContext(string.toStdU16String());
    }
    size_t cursorPosition = static_cast<size_t>(ui->lineEdit->cursorPosition());
    if (string.isEmpty()) [[unlikely]] {
        ui->structureLabel->setText("欢迎使用CHelper");
        ui->descriptionLabel->setText("作者：Yancey");
        ui->errorReasonLabel->setText(nullptr);
    } else {
        ui->structureLabel->setText(QString::fromStdU16String(context->getStructure()));
        ui->descriptionLabel->setText(QString::fromStdU16String(context->getParamHint(cursorPosition)));
        const auto errorReasons = context->getErrorReasons();
        if (errorReasons.empty()) [[unlikely]] {
            ui->errorReasonLabel->setText(nullptr);
        } else if (errorReasons.size() == 1) [[unlikely]] {
            ui->errorReasonLabel->setText(toQString(errorReasons[0]->getMessage()));
        } else {
            std::u16string result = u"可能的错误原因：";
            for (size_t i = 0; i < errorReasons.size(); ++i) {
                const auto &errorReason = errorReasons[i];
                result.append(fmt::format(u"\n{}. {}", i, errorReason->getMessage()));
            }
            ui->errorReasonLabel->setText(QString::fromStdU16String(result));
        }
    }
    static_cast<SuggestionModel *>(ui->listView->model())->setSuggestions(context->getSuggestions(cursorPosition));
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
