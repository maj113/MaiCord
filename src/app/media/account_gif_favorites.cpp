#include "maicord/app/media/account_gif_favorites.hpp"
#include "maicord/app/net/rest_client.hpp"
namespace maicord {
RestClientSubmitResult account_frecency_settings(RestClient* rest, AccountGifFavoritesOperation operation,
                                                 ConstSlice<u8> patch, u64 request) noexcept {
    const RestClientSubmitResult invalid{RestClientSubmitError::invalid_input};
    if (!rest || !request)
        return invalid;
    if (operation == AccountGifFavoritesOperation::cancel) {
        if (patch.count)
            return invalid;
        return rest_client_cancel_result(rest, request);
    }
    const bool update = operation == AccountGifFavoritesOperation::update;
    if (operation > AccountGifFavoritesOperation::update || update != (patch.count != 0))
        return invalid;
    static constexpr char target[] = "/api/v9/users/@me/settings-proto/2";
    return rest_client_submit_user_settings(
        rest,
        {{reinterpret_cast<const u8*>(target), sizeof(target) - 1},
         patch,
         {kRestUserSettingsRouteId, 0, update ? RestMethod::patch : RestMethod::get,
          RestMajorParameter::none},
         request,
         kRestClientDefaultTimeoutMs,
         update},
        kRestClientMaximumResponseBytes);
}
} // namespace maicord
