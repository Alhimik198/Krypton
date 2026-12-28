#pragma once

// Choosing where Krypton keeps the player's work (Core/DataPlace.h). Render thread.

namespace Krypton::UI::DataPlaceUI
{
	void DrawNotice();  // a line in the left panel while something is to be done
	void DrawLine();    // where the data are now, with a button that opens the window
	void DrawWindow();  // the window itself, when open
	bool IsOpen();
}
