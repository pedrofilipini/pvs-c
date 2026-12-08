package org.pvsc.solar.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import org.pvsc.solar.data.Profile

/**
 * The place's name at the top ("Home ▾"): tapping it lists the places to switch to, and adds,
 * renames or removes one.
 */
@Composable
fun PlacePicker(
    place: Profile,
    places: List<Profile>,
    pairedHere: Boolean,
    onSwitch: (String) -> Unit,
    onAdd: (String) -> Unit,
    onRename: (String) -> Unit,
    onRemove: () -> Unit,
    /** open from the start: for the screenshots */
    startOpen: Boolean = false,
) {
    var open by remember { mutableStateOf(startOpen) }
    /** "add", "rename" or "remove": the dialog that is open */
    var dialog by rememberSaveable { mutableStateOf<String?>(null) }
    Box {
        Row(
            Modifier.clip(MaterialTheme.shapes.small).clickable { open = true },
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(place.name, style = MaterialTheme.typography.titleLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Icon(Icons.Filled.ArrowDropDown, contentDescription = "Change place")
        }
        DropdownMenu(expanded = open, onDismissRequest = { open = false }) {
            places.forEach { p ->
                DropdownMenuItem(
                    text = { Text(p.name) },
                    leadingIcon = { if (p.id == place.id) Icon(Icons.Filled.Check, null) else Spacer(Modifier.size(24.dp)) },
                    onClick = { open = false; onSwitch(p.id) },
                )
            }
            HorizontalDivider()
            DropdownMenuItem(text = { Text("Add a place") }, leadingIcon = { Icon(Icons.Filled.Add, null) }, onClick = { open = false; dialog = "add" })
            // these act on the place that is shown (the ticked one)
            DropdownMenuItem(text = { Text("Rename") }, leadingIcon = { Icon(Icons.Filled.Edit, null) }, onClick = { open = false; dialog = "rename" })
            if (places.size > 1)
                DropdownMenuItem(text = { Text("Remove") }, leadingIcon = { Icon(Icons.Filled.Delete, null) }, onClick = { open = false; dialog = "remove" })
        }
    }
    when (dialog) {
        "add", "rename" -> {
            val adding = dialog == "add"
            var name by rememberSaveable(dialog) { mutableStateOf(if (adding) "" else place.name) }
            AlertDialog(
                onDismissRequest = { dialog = null },
                title = { Text(if (adding) "Add a place" else "Rename ${place.name}") },
                text = {
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        if (adding) Text(
                            "Another home with a collector, such as a relative's. Next, the app asks for that collector: " +
                                "be on that place's Wi‑Fi, or scan its dashboard's code.",
                        )
                        OutlinedTextField(
                            value = name, onValueChange = { name = it }, singleLine = true,
                            label = { Text("Name") }, placeholder = { Text("Dad's house") },
                            keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.Sentences),
                        )
                    }
                },
                confirmButton = {
                    TextButton(enabled = name.isNotBlank(), onClick = {
                        if (adding) onAdd(name) else onRename(name)
                        dialog = null
                    }) { Text(if (adding) "Add" else "Save") }
                },
                dismissButton = { TextButton(onClick = { dialog = null }) { Text("Cancel") } },
            )
        }
        "remove" -> AlertDialog(
            onDismissRequest = { dialog = null },
            title = { Text("Remove ${place.name}?") },
            text = {
                Text(
                    "The app forgets this place and its collector" +
                        (if (pairedHere) ", and its pairing for away from home. Also remove this phone on that " +
                            "collector's dashboard (System › Away from home), so its key stops working there too." else "."),
                )
            },
            confirmButton = { TextButton(onClick = { onRemove(); dialog = null }) { Text("Remove") } },
            dismissButton = { TextButton(onClick = { dialog = null }) { Text("Cancel") } },
        )
    }
}
