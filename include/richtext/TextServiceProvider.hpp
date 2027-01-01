#ifndef RICHTEXT_TEXT_SERVICE_PROVIDER_HPP
#define RICHTEXT_TEXT_SERVICE_PROVIDER_HPP

/**
 * 共有インターフェース (TextService.h) の提供側。描画用コア (TextBlock.hpp) をそのまま見せる
 */

#include "richtext/TextBlock.hpp"
#include "richtext/TextService.h"

namespace richtext {

struct TextServiceOptions {
    /// フォントの実体をホストの機構から取る。addFont の key はその openFace に渡る。
    /// FLAG_FONT_DATA は立たない
    std::shared_ptr<FontBackend> backend;
    /// backend が無いときの addFont の key → バイト列
    FontByteLoader loader;
    /// あれば、createFontSet() は新しい組を作らず、これを指すものを返す。backend と loader は使わない。
    /// release() しても登録は残る（clear() は中身を消す）
    std::shared_ptr<FontSet> sharedFonts;
    /// FLAG_THREAD_SAFE を立てるか。backend などが 1 つのスレッドでしか使えないなら false にする
    bool threadSafe = true;
};

/// 戻り値を持っている間だけ使える。作ったものをすべて release() してから手放すこと
std::shared_ptr<service::Service> createTextService(const TextServiceOptions& options = TextServiceOptions());

} // namespace richtext

#endif // RICHTEXT_TEXT_SERVICE_PROVIDER_HPP
