// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "ThirdPartyNoticesDialog.g.h"
#include "pch.h"

#include <memory>
#include <string>

namespace winrt::TelaViva::implementation
{
    struct ThirdPartyNoticesDialog : ThirdPartyNoticesDialogT<ThirdPartyNoticesDialog>
    {
        ThirdPartyNoticesDialog();
        // Clears the alive flag, so a read that is still pending never shows text in a destroyed dialog.
        ~ThirdPartyNoticesDialog();

    private:
        // Starts the background read of the notices when the dialog opens. The UI is updated on the UI thread.
        void startLoading();
        // Shows the notices, or the missing note when the build has none. Runs on the UI thread.
        void showText(const std::string& notices);
        // Moves to the next match (forward) or the previous one, wrapping at the ends of the text.
        void find(bool forward);
        // Enables or disables the find box and both buttons together. They stay off until the notices are shown.
        void setFindEnabled(bool enabled);

        // True from Opened until Closed or destruction. A read that finishes after either is dropped.
        std::shared_ptr<bool> alive_;
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct ThirdPartyNoticesDialog : ThirdPartyNoticesDialogT<ThirdPartyNoticesDialog, implementation::ThirdPartyNoticesDialog>
    {
    };
}
