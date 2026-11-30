import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// Message dialog with standard buttons, in the Porta dialog style.
PortaDialog {
    id: dialog

    property alias text: dialogLabel.dialogText
    property alias showSpinner: dialogSpinner.visible
    property string imageSrc

    property string helpText
    property string helpUrl: ""
    property string helpTextSeparator : " "

    onOpened: {
        // Force keyboard focus on the label so keyboard navigation works
        if (dialogButtonBox.count > 0) {
            dialogButtonBox.itemAt(dialogButtonBox.count - 1).forceActiveFocus(Qt.TabFocus)
        }
    }

    RowLayout {
        width: dialog.availableWidth
        spacing: 16

        PortaSpinner {
            id: dialogSpinner
            visible: false
            size: 24
            Layout.alignment: Qt.AlignTop
        }

        PText {
            property string dialogText

            id: dialogLabel
            Layout.fillWidth: true
            Layout.maximumHeight: 400
            text: dialogText + ((helpUrl !== "" && helpText && (standardButtons & Dialog.Help)) ? (helpTextSeparator + helpText) : "")
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            verticalAlignment: Text.AlignTop
        }
    }

    footer: DialogButtonBox {
        id: dialogButtonBox
        standardButtons: helpUrl !== "" ? dialog.standardButtons : (dialog.standardButtons & ~Dialog.Help)
        alignment: Qt.AlignRight
        spacing: 8
        leftPadding: 24
        rightPadding: 24
        topPadding: 0
        bottomPadding: 24

        background: Item {}

        delegate: PortaButton {
            kind: (DialogButtonBox.buttonRole === DialogButtonBox.AcceptRole ||
                   DialogButtonBox.buttonRole === DialogButtonBox.YesRole) && dialogButtonBox.count > 1 ? "filled" : "text"

            Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocus)
            Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
        }

        onHelpRequested: {
            Qt.openUrlExternally(helpUrl)
            close()
        }
    }
}
