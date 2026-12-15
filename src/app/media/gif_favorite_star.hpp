#pragma once

namespace maicord::app_detail {
// The favourite star on GIFs in the message list (.gif attachments and image
// embeds, and looping GIFV embeds). It shows while the GIF is hovered.

// Publishes the hovered GIF's favourite state to the renderer, loading the
// saved favourites when a GIF is first hovered. Once per frame.
void application_gif_favorite_star_synchronize() noexcept;
// Pure pointer query for cursor resolution: true over a GIF's star.
bool application_gif_favorite_star_target(float x, float y) noexcept;
// Primary-button press: on a GIF's star, saves or removes the GIF and
// consumes the press. Only WM_LBUTTONDOWN routes may call it.
bool application_gif_favorite_star_press(float x, float y) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch media viewer's star (its top bar's, ui_image_viewer_star): the same synchronize publishes the open
// viewer's current item to it (a GIF the message list stars too, in the same state), and a tap on it saves or removes
// that GIF as the press above does. False when the viewer shows no GIF.
bool application_gif_favorite_viewer_press() noexcept;
#endif
}
