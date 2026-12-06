from django.db import migrations, models


class Migration(migrations.Migration):

    dependencies = [
        ('web', '0081_remove_entities_pages'),
    ]

    operations = [
        migrations.AlterField(
            model_name='entity',
            name='entity_type',
            field=models.CharField(choices=[('light', 'Light'), ('switch', 'Switch'), ('button', 'Button'), ('thermostat', 'Thermostat'), ('media_player', 'Media Player'), ('cover', 'Cover'), ('todo', 'Todo')], max_length=64),
        ),
    ]
