////////////////////////////////////////////////////////////////////////////
//	Spreadsheet — ITS VERBS: compose the report, and arrange the settings it composes by
////////////////////////////////////////////////////////////////////////////

#include "gridBox.h"
#include "core/picturePredefined.h"                   // the standard pictures for this control's two verbs
#include "backend/system/value/valueDataComposition.h"   // the composition the Generate verb runs
#include "backend/spreadsheetModel.h"   // the model this control is moving onto
#include "backend/settings/settingsComposer.h"            // ibSettingsCategory — which shelf a report's settings sit on
#include "backend/backend_exception.h"                    // ibBackendInterruptException — a read stopped, not failed
#include "backend/backend_mainFrame.h"                    // ibBackendDocFrame::RefreshFrame — a composed report nobody asked a frame for
#include "backend/backend_composition.h"                  // ibVariantCaption — what the picker shows of a variant
#include "backend/session/session.h"                      // ibSession — whose queue a compose is delivered on
#include "backend/choiceRequest.h"                        // ibRequestMenu — a variant, picked from the popup menu
#include "frmserver/win/dlgs/settings/savedSettings.h"    // ibDialogSavedSettings — the reader's shelf
#include "frmserver/win/dlgs/settings/composer/composerSettings.h"   // ibDialogComposerSettings — the reader's settings window
#include "frmserver/visualView/visualHost.h"              // ibFormVisualEditView — the host a delivered compose updates the box on
#include "frmserver/docView/templates/docViewSpreadsheet.h"   // the document a delivered sheet goes into

// (No ids of its own any more: the verbs are the MODEL's and their ids are named there —
//  ibSpreadsheetModelCommand in spreadsheetModel.h. This control lays them out and hands them back.)

namespace {

// ⭐⭐ THE VARIANT PICKER — what the author named, put to the person as the desktop's popup menu, and picking one IS setting
// a setting (Max, 2026-08-26: "you press it on a list or a report, the variants drop down, and you just pick
// — it is the same as if you had set a user setting"). No mechanism of its own: a variant is a WRAPPER over a
// setting, so the act is `SetUserSettingsDesc(variants[n].m_settings)` and nothing else — there is no stored
// "active variant" to keep in step.
void ibChooseVariant(ibDataComposer& composer)
{
	const std::vector<ibVariantDescription>& variants = composer.GetVariants();
	const ibSettingsDescription inForce = composer.GetCurrentSettingsDesc();

	std::vector<ibMenuItem> menu;
	for (size_t i = 0; i < variants.size(); ++i) {
		ibMenuItem item;
		item.id = static_cast<std::int32_t>(i);
		// WHAT THE PICKER SHOWS — the synonym in the application's language, else the name, else its place
		// in the list: not a caption anybody wrote, but what an unnamed variant HAS, and a blank line in a menu
		// cannot be clicked with any confidence.
		item.caption = ibVariantCaption(variants[i]);
		if (item.caption.IsEmpty())
			item.caption = ibString::Format(_("Variant %u"), static_cast<unsigned>(i + 1));
		// ⭐ AND THE ONE IN FORCE IS TICKED — by COMPARING the settings against what COMPOSES, because there is
		// no stored "active variant" to read. Asked of the reader's section instead, nothing would be ticked
		// until they had picked something, while variant zero plainly composes.
		item.checked = inForce == variants[i].m_settings;
		menu.push_back(item);
	}

	std::int32_t chosen = 0;
	if (!ibRequestMenu(menu, chosen))
		return;   // closed without choosing — nothing changes

	// …AND THAT IS THE WHOLE ACT. The same call accepting the settings makes.
	composer.SetUserSettingsDesc(variants[static_cast<size_t>(chosen)].m_settings);
}

}   // namespace

ibValueGridBox::ibStandardCommandSet ibValueGridBox::GetStandardCommands(const ibFormType& formType)
{
	// The commands are the MODEL's — read straight off the field.
	ibValueSpreadsheetModel* model = m_spreadsheetModel;
	if (model == nullptr)
		return ibStandardCommandSet();

	// ⭐⭐ THE BOX DECLARES NOTHING OF ITS OWN. What can be done is a fact about the MODEL — a
	// composer offers Compose and Settings, a spreadsheet document offers nothing at all — and this
	// control only lays the store out into real actions, carrying each one's modify and default flags and its key.
	// The same shape a tablebox uses, and the reason the same verbs appear wherever a composition is shown.
	ibStandardCommandSet actionData(this);

	std::vector<ibCommandItem> commands;
	model->GetCommandCollection(formType, commands);
	for (const ibCommandItem& c : commands) {
		if (c.m_actionId == ibNOT_FOUND)
			actionData.AddSeparator();
		else
			actionData.AddAction(c.m_name, c.m_caption, c.m_pictureDescription, c.m_pictureAndText, c.m_actionId)
				.SetKind(c.m_kind).SetModify(c.m_modifiesData).SetDefault(c.m_default).SetShortcut(c.m_shortcut);
	}

	return actionData;
}

void ibValueGridBox::CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm)
{
	// ⭐ EVERYTHING GOES THROUGH THE MODEL. Whatever stands behind the source — a composer that reads
	// and lays out a result, or a sheet that simply copies itself — answers the same call (Max,
	// 2026-08-20: "everything that acts as a source copies itself into what it is handed").
	ibValueSpreadsheetModel* model = m_spreadsheetModel;
	if (model == nullptr)
		return;

	switch (lNumAction)
	{
	case ibSpreadsheetModelCommand_Compose:
	{
		// ⭐⭐ THE MODEL FILLS ITS OWN SHEET. This control neither builds a document nor installs one:
		// it asks for data and shows what came back. Whoever is behind the source — a composer that
		// reads, a sheet that already is its own result — answers the same call.
		//
		// COMPOSED IN THE BACKGROUND, the way a list reads its pages: a report can take seconds, and a
		// session frozen for those seconds cannot answer its client, scroll or cancel. The fetch belongs
		// to the model, so this control never learns how — or whether — a run was rented.
		// (THE SETTING IS ALREADY IN THE COMPOSER — put there when the model arrived, and replaced
		//  when the reader accepted their settings. Supplying it again here would be a second place
		//  deciding what is in force.)
		// The progress the client shows (Composing): the sheet on show is composed until this run is delivered — or till
		// another Compose puts its own word in place of this one, or another sheet takes its place.
		const std::shared_ptr<void> composing = std::make_shared<bool>(true);
		m_gridDocument->GetSpreadsheetDocument()->SetComposing(composing);

		ibValuePtr<ibValueSpreadsheetModel> keepModel(model);   // the run outlives this call
		// 🛑 THE CONTROL IS NOT KEPT ALIVE BY THE RUN, and must not be: a form closes when its reader
		// closes it, whatever a report is doing. So the delivery hop carries a TOKEN and asks whether
		// this control is still there before touching it — the same one the paged dataview carries,
		// for the same reason (a weak reference writes into the control as it dies, racing the worker's copy).
		std::shared_ptr<bool> alive = m_aliveToken;
		ibValueGridBox* self = this;
		// …and WHOSE QUEUE it comes back on: the session the press came in on, which this box and the
		// person it reports to both belong to.
		ibSession* const session = ibSession::Current();
		const auto work = [self, alive, keepModel, session, composing = std::weak_ptr<void>(composing)]() {
			ibString failure;
			bool cancelled = false;
			ibSettingsDescription composedWith;
			try {
				// THE MODEL FILLS ITS OWN SHEET — this control asked for data, not for a document.
				keepModel->Compose();
				// …and the setting it filled it by, read after the run resolved its composition (the author's variants
				// reach the composer there): what the sheet is outdated against (ComposeState).
				composedWith = keepModel->GetModelComposer().GetCurrentSettingsDesc();
			}
			catch (const ibBackendInterruptException&) {
				// ⭐ STOPPED, NOT FAILED — the form was closed, or Compose pressed again, while this run read.
				// Nothing to report: whoever cancelled it is the one who asked.
				cancelled = true;
			}
			catch (const ibCoreException& error) {
				failure = error.GetErrorDescription();
			}

			// BACK ON THE SESSION'S OWN THREAD to deliver it — the box is the session's, and so is the
			// person a refusal is said to.
			std::function<void()> deliver = [self, alive, keepModel, failure, cancelled, composedWith, composing]() {
				if (!*alive)
					return;   // the form closed while the report was being built
				if (composing.expired())
					return;   // …or another run, another sheet, took this one's place
				// 🛑 WHY IT WAS NOT COMPOSED IS SAID OVER THE SHEET, where the wheel turned: in the log's panel, which may not be
				// open, it read as "the button does nothing" (Max, 2026-08-20), and in a window of its own it stood over the
				// whole program (Max, 2026-12-29). None: it was composed — or stopped, which is no refusal.
				self->m_gridDocument->GetSpreadsheetDocument()->SetComposeError(failure);
				// Its ComposeState says so, whatever came of the run — the next frame draws the box anew.
				ibFormVisualDocument* const document = self->GetVisualDocument();
				if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
					host->UpdateControl(self);

				if (cancelled)
					return;   // the sheet on show stays what it was; the run that replaced this one delivers its own

				// The composer swapped the sheet it holds, so the box shows it, and its version moves. Refused, it holds the one
				// before, and that stays on show as it was.
				if (failure.IsEmpty()) {
					self->m_gridDocument->SetSpreadsheetDocument(keepModel->GetSpreadsheetDocument());
					self->m_composedSettings = composedWith;
				}
				// …and the client is told: nobody asked for this frame, so nobody would see it until they asked for another.
				if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
					frame->RefreshFrame();
			};
			// Delivered on the session's queue and not waited for — so what the delivery throws is said in the task,
			// nobody holding its future.
			if (session != nullptr)
				session->Submit([deliver = std::move(deliver)]() {
					try {
						deliver();
					}
					catch (const std::exception& err) {
						ibJournalWarning(ibT("gridbox"), ibT("a composed report was not delivered: %s"), ibString::FromUTF8(err.what()));
					}
					catch (...) {
						ibJournalWarning(ibT("gridbox"), ibT("a composed report was not delivered"));
					}
				});
			else
				deliver();   // no session to go back to — delivered where the read ended
		};
		// …OR REFUSED BEFORE A READ WAS RENTED — a query that does not hold up, a parameter that could not be worked out:
		// nothing is composed, and the frame this press ends with says it the same way.
		try {
			model->SubmitFetchAsync(work);
		}
		catch (const ibBackendInterruptException&) {
			m_gridDocument->GetSpreadsheetDocument()->SetComposing(nullptr);
			throw;   // stopped, not refused: whoever stopped the session is the one to hear it
		}
		catch (const ibCoreException& error) {
			m_gridDocument->GetSpreadsheetDocument()->SetComposeError(error.GetErrorDescription());
		}
		break;
	}
	case ibSpreadsheetModelCommand_Settings:
		// THE COMPOSER'S OWN SETTINGS, arranged by the person reading the report. The composer LIVES IN
		// THE MODEL: when the model is one, it IS the settings — through the model's own pair, the road
		// the list takes: a COPY of the setting in force is edited, and on acceptance it is set back on
		// the model (SetUserSettingsDesc). Nothing is kept on this side — the active setting lives in the
		// model's composer, which the schema does not serialise; the author's default is untouched
		// (Max, 2026-08-24).
		//
		// The edit itself is an editor of its own, outside the runtime — a service of the protocol, as
		// the person's own arrangement of a form is (ibValueForm::ChangeForm).
		//
		// ⭐ …AND THE SHEET ON SHOW STAYS THE ONE THAT WAS BUILT, as after a variant: a report is re-formed when the
		// person says Compose, and until then the box says it is outdated (ComposeState) (Max, 2026-10-12).
		ibDialogComposerSettings::ShowUserSettings(model);
		break;
	case ibSpreadsheetModelCommand_Variants:
		// ⭐ THE SAME ACT AS ACCEPTING THE SETTINGS, said in one gesture: the variant's setting becomes
		// the reader's. The sheet on show stays the one that was BUILT — a report is not a list, and it
		// is re-formed when the person says so (Compose), which is when the setting is taken into account.
		//
		// 🛑 THE VARIANTS REACH THE COMPOSER LAZILY, and asking without saying so read an empty list: a
		// report just opened has its variants in the DESCRIPTION and not yet in the composer — the first
		// press showed nothing and the second one worked (Max, 2026-08-26). The model's own verb brings
		// the composer up to date, and the composer is read after it.
		if (ibValueDataComposition* const composition = ResolveComposition())
			composition->RefreshComposerSettings();
		ibChooseVariant(model->GetModelComposer());
		break;
	case ibSpreadsheetModelCommand_RestoreSettings:
		// ⭐ THE READER'S OWN SHELF — which of the settings THEY kept to put on. Ends in the same
		// single call as the variant picker above (SetUserSettingsDesc), so a restored setting and a
		// chosen variant are indistinguishable from here down. The sheet on show stays the one that
		// was BUILT — a report is re-formed when the person says Compose.
		//
		// ⭐ ADDRESSED BY THE BINDING'S LEAF — the composer's metaId for a report. The composer itself
		// comes off the base model, so nothing is cast anywhere.
		ibDialogSavedSettings::Show(model->GetModelComposer(), ibDialogSavedSettings::Mode::Restore,
			ibSettingsCategory::Composer, SettingsObjectKey(), GetMetaData());
		break;
	case ibSpreadsheetModelCommand_SaveSettings:
		// …and the opposite act: where to put what is in force.
		ibDialogSavedSettings::Show(model->GetModelComposer(), ibDialogSavedSettings::Mode::Save,
			ibSettingsCategory::Composer, SettingsObjectKey(), GetMetaData());
		break;
	default:
		// ⭐ ANYTHING ELSE IS THE MODEL'S OWN COMMAND — the id came out of its store, so it goes
		// straight back there. Same rule the tablebox follows: this control's ids are its own (high
		// base), everything unknown belongs to whatever is bound.
		model->CallAsModelCommand(lNumAction, srcForm);
		break;
	}

	// ⭐ …AND WHAT IT DID IS WHAT THE BOX SHOWS NOW — said once more, after the act. A command that asks the person on
	// the way (the settings window, the variants' menu, the shelf) sent the box in the frame of its question, before
	// the setting changed; the frame after it would not carry the box again, and its ComposeState would never say
	// the sheet is outdated.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(this);
}

//**********************************************************************************
//*                                   Data										   *
//**********************************************************************************
